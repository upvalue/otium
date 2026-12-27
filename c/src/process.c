#include "internal.h"
#include <stdlib.h>
#include <string.h>
#ifndef OTIUM_FREESTANDING
#include <unistd.h>
#endif

#if defined(OTIUM_FREESTANDING)
#define SYSTEM_NAME ":none"
#elif defined(__EMSCRIPTEN__)
#define SYSTEM_NAME ":web"
#elif defined(__APPLE__)
#define SYSTEM_NAME ":macos"
#elif defined(__linux__)
#define SYSTEM_NAME ":linux"
#elif defined(_WIN32)
#define SYSTEM_NAME ":windows"
#else
#define SYSTEM_NAME ":unix"
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
#define MACHINE_NAME ":arm64"
#elif defined(__x86_64__) || defined(_M_X64)
#define MACHINE_NAME ":x86-64"
#elif defined(__wasm__)
#define MACHINE_NAME ":wasm"
#elif defined(__riscv)
#define MACHINE_NAME ":riscv"
#elif defined(__arm__)
#define MACHINE_NAME ":arm"
#else
#define MACHINE_NAME ":unknown"
#endif

bool ot_set_arguments(ot_state* rt, const char* script, size_t count,
                      const char* const* arguments) {
  if (!oti_host_entry(rt)) return false;
  if (count && !arguments) return oti_error(rt, "missing argument array");
  size_t base = rt->sp;
  oti_push(rt, script ? oti_string(rt, script) : OT_NIL);
  for (size_t i = 0; i < count; i++) {
    if (!arguments[i]) return oti_error(rt, "null argument string");
    oti_push(rt, oti_string(rt, arguments[i]));
  }
  ot_value list = oti_pop_list(rt, base + 1);
  rt->sp = base;
  if (!list) return false;
  rt->process_values[0] = list;
  rt->process_values[1] = rt->stack[base];
  return true;
}

static bool environment_string(ot_value value, bool name) {
  if (!oti_kind(value, K_STRING)) return false;
  size_t length = oti_bytes_length(value);
  const uint8_t* bytes = oti_bytes_data(value);
  return !memchr(bytes, 0, length) && (!name || (length && !memchr(bytes, '=', length)));
}

/* The variable name for getenv and setenv!, or NULL after recording an error. */
static const char* process_variable(ot_state* rt, const oti_builtin_def* self, size_t first) {
  if (!environment_string(rt->stack[first], true)) {
    oti_type_error(rt, self->name, "an environment variable name", rt->stack[first]);
    return NULL;
  }
  return (const char*)oti_bytes_data(rt->stack[first]);
}

BUILTIN(process_getenv) {
  const char* name = process_variable(rt, self, first);
  if (!name) return 0;
  const char* value = getenv(name);
  return value ? oti_text(rt, K_STRING, value, strlen(value)) : OT_NIL;
}

BUILTIN(process_setenv) {
  const char* name = process_variable(rt, self, first);
  if (!name) return 0;
  ot_value value = rt->stack[first + 1];
  if (value != OT_NIL && !environment_string(value, false))
    return oti_fail_type(rt, "otium.process/setenv!", "a string without NUL or nil", value);
  int result = value == OT_NIL ? unsetenv(name) : setenv(name, (char*)oti_bytes_data(value), 1);
  if (result) return oti_fail(rt, "could not change the environment");
  return OT_NIL;
}

/* What the runtime was built for, as keywords. */
BUILTIN(process_system) { return oti_name(rt, K_KEYWORD, self->op ? MACHINE_NAME : SYSTEM_NAME); }

BUILTIN(process_id) {
#ifdef OTIUM_FREESTANDING
  return oti_errorf(rt, "%s is not available in this build", self->name) ? OT_NIL : 0;
#else
  return ot_int(getpid());
#endif
}

BUILTIN(process_script_name) { return rt->process_values[1]; }

/* (on-interrupt! 'app.main/interrupted): have ^C call the global with that
 * name on the main thread instead of ending the program, or nil to end it. */
BUILTIN(process_on_interrupt) {
  ot_value name = rt->stack[first];
  uint32_t global = UINT32_MAX;
  if (name != OT_NIL) {
    if (!oti_kind(name, K_SYMBOL)) return oti_fail_type(rt, self->name, "a symbol or nil", name);
    size_t length;
    const char* text = oti_text_bytes(name, &length);
    global = oti_lookup_global(rt, text, length);
    if (global == UINT32_MAX) return oti_fail(rt, "on-interrupt!: no global has that name");
  }
  rt->interrupt_handler = global;
  return OT_NIL;
}

/* A new list each time, since callers may change theirs. */
BUILTIN(process_arguments) {
  size_t base = rt->sp;
  for (ot_value p = rt->process_values[0]; p != OT_EMPTY; p = oti_cdr(p)) oti_push(rt, oti_car(p));
  return oti_pop_list(rt, base);
}

/* otium.memory reads these. Allocation is cumulative: bytes collections have
 * reclaimed plus bytes still held. */
static ot_value memory_counter(uint64_t value) {
  uint64_t limit = (uint64_t)(INTPTR_MAX / 2);
  return ot_int((intptr_t)(value > limit ? limit : value));
}

BUILTIN(memory_allocated) {
  const oti_heap* h = &rt->heap;
  uint64_t allocated = h->allocated_bytes, current = h->start ? h->used : 0;
  return memory_counter(current > UINT64_MAX - allocated ? UINT64_MAX : allocated + current);
}

BUILTIN(memory_collections) { return memory_counter(rt->heap.collections); }

/* (%heap-stat n): one heap statistic as an integer, so reading it allocates
 * nothing. 0 live bytes after the last collection, 1 bytes in use, 2 the most
 * in use at a collection, 3 bytes held in blocks and large objects, 4 the
 * limit, 5 collections, 6 nanoseconds spent collecting, 7 the longest
 * collection, 8 bytes reclaimed, 9 bytes copied. */
BUILTIN(memory_heap_stat) {
  ot_value n = rt->stack[first];
  if (!ot_is_int(n)) return oti_fail_type(rt, "otium.memory/%heap-stat", "an integer", n);
  const oti_heap* h = &rt->heap;
  uint64_t value;
  switch (ot_to_int(n)) {
    case 0: value = h->live_bytes; break;
    case 1: value = oti_heap_used(h); break;
    case 2: value = h->peak_used; break;
    case 3: value = h->blocks_used * OTI_BLOCK + h->large_bytes; break;
    case 4: value = h->limit; break;
    case 5: value = h->collections; break;
    case 6: value = h->pause_nanoseconds; break;
    case 7: value = h->longest_pause; break;
    case 8: value = h->reclaimed_bytes; break;
    case 9: value = h->copied_bytes; break;
    default: oti_error(rt, "unknown heap statistic"); return 0;
  }
  return memory_counter(value);
}

const oti_builtin_def oti_process_builtins[] = {
    {"otium.process/arguments", 0, 0, process_arguments},
    {"otium.process/script-name", 0, 0, process_script_name},
    {"otium.process/getenv", 1, 1, process_getenv},
    {"otium.process/setenv!", 2, 2, process_setenv},
    {"otium.process/system", 0, 0, process_system, .op = 0},
    {"otium.process/machine", 0, 0, process_system, .op = 1},
    {"otium.process/id", 0, 0, process_id},
    {"otium.memory/%allocated", 0, 0, memory_allocated},
    {"otium.memory/%collections", 0, 0, memory_collections},
    {"otium.memory/%heap-stat", 1, 1, memory_heap_stat},
    {"otium.process/on-interrupt!", 1, 1, process_on_interrupt},
    {0},
};
