#include "internal.h"
#include <stdlib.h>
#include <string.h>

bool ot_set_arguments(ot_state* rt, const char* script, size_t count,
                      const char* const* arguments) {
  if (!oti_host_entry(rt)) return false;
  if (count && !arguments) return oti_error(rt, "missing argument array");
  ot_value v[] = {OT_EMPTY, OT_NIL, OT_NIL};
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, v, 3);
  bool ok = true;
  if (script) {
    v[1] = oti_text(rt, K_STRING, script, strlen(script));
    ok = v[1] != 0;
  }
  for (size_t i = count; ok && i; i--) {
    if (!arguments[i - 1]) {
      ok = oti_error(rt, "null argument string");
      break;
    }
    v[2] = oti_text(rt, K_STRING, arguments[i - 1], strlen(arguments[i - 1]));
    if (!v[2]) {
      ok = false;
      break;
    }
    ot_value pair = oti_alloc(rt, K_PAIR, 2, 0);
    if (!pair) {
      ok = false;
      break;
    }
    oti_as_pair(pair)->car = v[2];
    oti_as_pair(pair)->cdr = v[0];
    v[0] = pair;
  }
  if (ok) {
    rt->process_values[0] = v[0];
    rt->process_values[1] = v[1];
  }
  oti_roots_pop(&rt->heap, &roots);
  return ok;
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

BUILTIN(process_script_name) { return rt->process_values[1]; }

BUILTIN(process_arguments) {
  ot_value live[] = {rt->process_values[0], OT_EMPTY, OT_NIL};
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, live, 3);
  bool ok = true;
  while (live[0] != OT_EMPTY) {
    ot_value pair = oti_alloc(rt, K_PAIR, 2, 0);
    if (!pair) {
      ok = false;
      break;
    }
    oti_as_pair(pair)->car = oti_car(live[0]);
    oti_as_pair(pair)->cdr = OT_EMPTY;
    if (live[1] == OT_EMPTY) live[1] = pair;
    else oti_as_pair(live[2])->cdr = pair;
    live[2] = pair;
    live[0] = oti_cdr(live[0]);
  }
  ot_value result = ok ? live[1] : 0;
  oti_roots_pop(&rt->heap, &roots);
  return result;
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
    {"otium.memory/%allocated", 0, 0, memory_allocated},
    {"otium.memory/%collections", 0, 0, memory_collections},
    {"otium.memory/%heap-stat", 1, 1, memory_heap_stat},
    {0},
};
