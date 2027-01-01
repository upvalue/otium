#include "internal.h"
#include <errno.h>
#ifndef OTIUM_FREESTANDING
#include <fcntl.h>
#include <unistd.h>
#endif
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef OTIUM_NATIVE
#include <sys/mman.h>
#endif
#ifndef OTIUM_BOOT_FILE
#define OTIUM_BOOT_FILE "otium.boot"
#endif
#ifndef OTIUM_VM_BOOT_FILE
#define OTIUM_VM_BOOT_FILE "otium-vm.boot"
#endif

bool oti_host_entry(ot_state* rt) {
  if (!rt->host_io_active) return true;
  rt->host_io_reentry = true;
  return oti_error(rt, "host I/O callback cannot reenter Otium");
}

static char out_of_memory[] = "out of host memory";

/* Start a record whose message has length bytes, or return NULL if one exists. */
static char* start_error(ot_state* rt, size_t length) {
  if (rt->error.set) return NULL;
  oti_error_record* e = &rt->error;
  *e = (oti_error_record){.set = true, .slots = {OT_NIL, OT_NIL, OT_NIL, OT_NIL}};
  rt->signaled = false;
  if (length < sizeof(e->inline_message)) return e->inline_message;
  e->message = length < SIZE_MAX ? malloc(length + 1) : NULL;
  if (!e->message) {
    e->message = out_of_memory;
    return NULL;
  }
  e->owned = true;
  return e->message;
}

__attribute__((format(printf, 3, 0))) static bool verror(ot_state* rt, const char* prefix,
                                                         const char* format, va_list arguments) {
  if (rt->error.set) return false;
  va_list copy;
  va_copy(copy, arguments);
  int length = vsnprintf(NULL, 0, format, copy);
  va_end(copy);
  size_t skip = prefix ? strlen(prefix) : 0;
  char* message = start_error(rt, length < 0 ? SIZE_MAX : skip + (size_t)length);
  if (message) {
    if (skip) memcpy(message, prefix, skip);
    vsnprintf(message + skip, (size_t)length + 1, format, arguments);
  }
  return false;
}

bool oti_error(ot_state* rt, const char* message) { return oti_errorf(rt, "%s", message); }

ot_value ot_native_error(ot_state* rt, const char* format, ...) {
  va_list arguments;
  va_start(arguments, format);
  verror(rt, NULL, format, arguments);
  va_end(arguments);
  return 0;
}

bool oti_errorf(ot_state* rt, const char* format, ...) {
  va_list arguments;
  va_start(arguments, format);
  verror(rt, NULL, format, arguments);
  va_end(arguments);
  return false;
}

bool oti_ffi_errorf(ot_state* rt, const char* reason, const char* format, ...) {
  if (rt->error.set) return false;
  char prefix[48];
  snprintf(prefix, sizeof(prefix), "FFI %s: ", reason);
  va_list arguments;
  va_start(arguments, format);
  verror(rt, prefix, format, arguments);
  va_end(arguments);
  rt->error.ffi_reason = reason;
  return false;
}

static void free_places(oti_error_place* places, size_t count) {
  for (size_t i = 0; i < count; i++) free(places[i].name);
  free(places);
}

void oti_release_error(oti_error_record* e) {
  if (e->owned) free(e->message);
  free(e->name);
  free(e->label);
  free_places(e->frames, e->frame_count);
  free_places(e->reached, e->reached_count);
  *e = (oti_error_record){.slots = {OT_NIL, OT_NIL, OT_NIL, OT_NIL}};
}

void oti_clear_error(ot_state* rt) { oti_release_error(&rt->error); }

void oti_take_error(ot_state* rt, oti_error_record* saved, oti_roots* roots) {
  *saved = rt->error;
  rt->error = (oti_error_record){.slots = {OT_NIL, OT_NIL, OT_NIL, OT_NIL}};
  oti_roots_push(&rt->heap, roots, saved->slots, 4);
}

void oti_restore_error(ot_state* rt, oti_error_record* saved, oti_roots* roots) {
  oti_roots_pop(&rt->heap, roots);
  oti_clear_error(rt);
  rt->error = *saved;
}

void oti_drop_error(ot_state* rt, oti_error_record* saved, oti_roots* roots) {
  oti_roots_pop(&rt->heap, roots);
  oti_release_error(saved);
}

bool oti_type_error(ot_state* rt, const char* who, const char* what, ot_value value) {
  if (oti_failed(rt)) return false;
  oti_out out = {0};
  oti_print(rt, &out, value, true);
  const char* text = oti_out_data(&out);
  oti_coded_errorf(rt, "E0401", "`%s` expected %s, got %s", who, what, text ? text : "a value");
  oti_out_free(&out);
  rt->error.who = who;
  rt->error.slots[OTI_ERROR_VALUE] = value;
  rt->error.has_value = true;
  return false;
}

bool oti_reader_error(ot_state* rt, const oti_reader* reader) {
  if (oti_failed(rt)) return false;
  const char* message = oti_diagnostic_message(reader->error_code);
  oti_coded_error(rt, reader->error_code, message ? message : reader->error);
  oti_error_at(rt, reader->error_offset);
  return false;
}

bool oti_tagged_error(ot_state* rt, const char* who, const char* tag, const char* message,
                      size_t count, const ot_value* values) {
  if (oti_failed(rt)) return false;
  oti_error(rt, message);
  oti_error_record* e = &rt->error;
  e->who = who;
  e->tag = tag;
  e->data_count = count < 3 ? count : 3;
  for (size_t i = 0; i < e->data_count; i++) e->slots[i] = values[i];
  return false;
}

ot_value oti_fail(ot_state* rt, const char* message) {
  oti_error(rt, message);
  return 0;
}

ot_value oti_cons(ot_state* rt, ot_value car, ot_value cdr) {
  ot_value live[] = {car, cdr};
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, live, 2);
  ot_value result = oti_alloc(rt, K_PAIR, 2, 0);
  if (result) {
    oti_as_pair(result)->car = live[0];
    oti_as_pair(result)->cdr = live[1];
  }
  oti_roots_pop(&rt->heap, &roots);
  return result;
}

bool oti_push(ot_state* rt, ot_value value) {
  size_t top = rt->sp;
  if (!value) return false;
  if (!oti_stack(rt, top + 1)) return false;
  rt->stack[top] = value;
  rt->sp = top + 1;
  return true;
}

ot_value oti_pop_list(ot_state* rt, size_t base) {
  ot_value list = oti_failed(rt) ? 0 : oti_list_from(rt, base, rt->sp - base);
  rt->sp = base;
  return list;
}

ot_value oti_pop_array(ot_state* rt, size_t base) {
  ot_value array = oti_failed(rt) ? 0 : oti_array_from(rt, base, rt->sp - base);
  rt->sp = base;
  return array;
}

bool oti_pop_field(ot_state* rt, size_t table, const char* key) {
  if (oti_failed(rt)) return false;
  ot_value k = oti_name(rt, K_KEYWORD, key);
  bool ok = k && oti_table_set(rt, rt->stack[table], k, rt->stack[rt->sp - 1]);
  rt->sp = rt->sp - 1;
  return ok;
}

ot_value oti_string(ot_state* rt, const char* text) {
  return oti_text(rt, K_STRING, text, strlen(text));
}

ot_value oti_name(ot_state* rt, unsigned kind, const char* text) {
  return oti_intern(rt, kind, text, strlen(text));
}

size_t oti_list_length(ot_value list) {
  /* slow follows at half speed: they meet only in a cycle. */
  size_t length = 0;
  for (ot_value slow = list; oti_kind(list, K_PAIR);) {
    list = oti_cdr(list);
    if (++length % 2) continue;
    slow = oti_cdr(slow);
    if (list == slow) return OTI_CYCLIC;
  }
  return list == OT_EMPTY ? length : OTI_IMPROPER;
}

bool oti_coded_error(ot_state* rt, const char* code, const char* message) {
  return oti_coded_errorf(rt, code, "%s", message);
}

bool oti_coded_errorf(ot_state* rt, const char* code, const char* format, ...) {
  bool fresh = !rt->error.set;
  va_list arguments;
  va_start(arguments, format);
  verror(rt, NULL, format, arguments);
  va_end(arguments);
  if (fresh && code) snprintf(rt->error.code, sizeof(rt->error.code), "%s", code);
  return false;
}

bool oti_grow(ot_state* rt, void** data, size_t* capacity, size_t needed, size_t width) {
  if (needed <= *capacity) return true;
  size_t next = *capacity ? *capacity : 16;
  while (next < needed) {
    if (next > SIZE_MAX / 2) return oti_error(rt, "allocation size overflow");
    next *= 2;
  }
  if (next > SIZE_MAX / width) return oti_error(rt, "allocation size overflow");
  void* new_data = realloc(*data, next * width);
  if (!new_data) return oti_error(rt, "out of host memory");
  *data = new_data;
  *capacity = next;
  return true;
}

bool oti_stack(ot_state* rt, size_t needed) {
  if (needed > rt->stack_limit) return oti_error(rt, "VM stack limit exceeded");
#ifdef OTIUM_CHECK_ROOTS
  /* Root-checking builds move the stack on every request, sized exactly, so a
   * pointer into it held across possible growth reads freed, poisoned memory. */
  size_t capacity = needed > rt->stack_capacity ? needed : rt->stack_capacity;
  ot_value* moved = malloc((capacity ? capacity : 1) * sizeof(ot_value));
  if (!moved) return oti_error(rt, "out of host memory");
  if (rt->stack_capacity) {
    memcpy(moved, rt->stack, rt->stack_capacity * sizeof(ot_value));
    memset(rt->stack, 0xdb, rt->stack_capacity * sizeof(ot_value));
  }
  free(rt->stack);
  rt->stack = moved;
  rt->stack_capacity = capacity;
#else
  if (!oti_grow(rt, (void**)&rt->stack, &rt->stack_capacity, needed, sizeof(ot_value)))
    return false;
#endif
  rt->stack_room = rt->stack_capacity < rt->stack_limit ? rt->stack_capacity : rt->stack_limit;
  return true;
}

void ot_set_interrupt_flag(ot_state* rt, volatile sig_atomic_t* flag) {
  rt->interrupt_flag = flag ? flag : &rt->interrupt_word;
}

void ot_request_interrupt(ot_state* rt, int reason) {
  *rt->interrupt_flag = reason;
  /* Every stack check at a function entry or loop head now fails. */
  __atomic_store_n(&rt->poll_limit, UINTPTR_MAX, __ATOMIC_RELAXED);
#ifndef OTIUM_FREESTANDING
  int saved = errno;
  if (rt->wake_pipe[1] >= 0) {
    char byte = 0;
    /* A full pipe already wakes the reader. GCC doesn't take a (void) cast
     * as ignoring write's result, so name it. */
    ssize_t written = write(rt->wake_pipe[1], &byte, 1);
    (void)written;
  }
  errno = saved;
#endif
}

void oti_drain_wake(ot_state* rt) {
#ifndef OTIUM_FREESTANDING
  char bytes[128];
  while (read(rt->wake_pipe[0], bytes, sizeof(bytes)) > 0) {}
#else
  (void)rt;
#endif
}

bool ot_set_frame_limit(ot_state* rt, size_t frames) {
  if (!frames || frames < rt->frame_count) return false;
  rt->frame_limit = frames;
  if (rt->frame_capacity > frames) rt->frame_capacity = frames;
  return true;
}

bool ot_interrupted(const ot_state* rt) { return rt->interrupted; }

static ot_value hook_value(const ot_state* rt, uint32_t global) {
  return global == UINT32_MAX ? V_UNBOUND : oti_global_value(rt, global);
}

static bool interrupt_now(ot_state* rt) {
  *rt->interrupt_flag = 0;
  oti_clear_pending(rt);
  rt->interrupted = true;
  oti_error(rt, "interrupted");
  return false;
}

/* With a handler, only interrupt points act on the flag; elsewhere it stays
 * set until the VM reaches one. */
bool ot_poll_interrupt(ot_state* rt) {
  if (!rt->interrupt_flag || !*rt->interrupt_flag) return true;
  if (!oti_unbound(hook_value(rt, rt->interrupt_handler))) return true;
  return interrupt_now(rt);
}

bool oti_interrupt_point(ot_state* rt) {
  if (!rt->interrupt_flag || !*rt->interrupt_flag) return true;
  if (rt->threads && !oti_thread_foreground(rt)) return true;
  if (oti_unbound(hook_value(rt, rt->interrupt_handler))) return interrupt_now(rt);
  ot_value reason = ot_int(*rt->interrupt_flag);
  *rt->interrupt_flag = 0;
  ot_value args = oti_cons(rt, reason, OT_EMPTY);
  if (!args) return false;
  ot_value result = oti_call_list(rt, hook_value(rt, rt->interrupt_handler), args);
  if (!result) return false;
  if (result != OT_TRUE) return true;
  *rt->interrupt_flag = 1;
  return interrupt_now(rt);
}

static bool set_hook(ot_state* rt, uint32_t* hook, const char* name) {
  if (!name) {
    *hook = UINT32_MAX;
    return true;
  }
  uint32_t global = oti_lookup_global(rt, name, strlen(name));
  if (global == UINT32_MAX) return oti_error(rt, "unbound global");
  *hook = global;
  return true;
}

bool ot_set_interrupt_handler(ot_state* rt, const char* name) {
  return set_hook(rt, &rt->interrupt_handler, name);
}

bool ot_set_load_hook(ot_state* rt, const char* name) { return set_hook(rt, &rt->load_hook, name); }

void oti_set_global(ot_state* rt, uint32_t cell, ot_value value) {
  rt->globals[cell].value = value;
#ifdef OTIUM_NATIVE
  if (rt->native_mode) rt->globals[cell].entry = oti_native_cell_entry(rt, value);
#endif
}

void oti_visit_exec(ot_state* rt, oti_exec* x, oti_root_visitor visit, void* context) {
  /* Slots above sp aren't visited, so a collection leaves them invalid. */
  if (x->stack_stale > x->sp) x->stack_stale = x->sp;
  for (size_t i = 0; i < x->sp; i++) visit(context, &x->stack[i]);
  for (size_t i = 0; i < 2 * x->handler_count; i++) visit(context, &x->handlers[i]);
  for (size_t i = 0; i < x->restart_count; i++) visit(context, &x->restarts[i]);
  for (size_t i = 0; i < 2; i++) visit(context, &x->restart_transfer[i]);
  for (size_t i = 0; i < x->cleanup_count; i++) visit(context, &x->cleanups[i]);
  for (size_t i = 0; i < 2 * x->param_count; i++) visit(context, &x->params[i]);
  visit(context, &x->condition_values[0]);
  visit(context, &x->pending_output);
  for (size_t i = 0; i < 4; i++) visit(context, &x->error.slots[i]);
  for (size_t i = 0; i < x->unwind_count; i++) {
    oti_pending* p = &x->unwinds[i].pending;
    for (size_t j = 0; j < 4; j++) visit(context, &p->error.slots[j]);
    visit(context, &p->condition);
    visit(context, &p->transfer[0]);
    visit(context, &p->transfer[1]);
  }
#ifdef OTIUM_NATIVE
  if (rt->native_mode) oti_native_visit_exec(rt, x, visit, context);
#else
  (void)rt;
#endif
}

/* Roots outside the LIFO list: global cells, and
 * the running thread's execution state, then every other thread's. */
static void visit_roots(void* data, oti_root_visitor visit, void* context) {
  ot_state* rt = data;
  for (size_t i = 0; i < rt->global_count; i++) {
    visit(context, &rt->globals[i].value);
    visit(context, &rt->global_info[i].doc);
  }
  oti_visit_exec(rt, &rt->exec, visit, context);
  oti_visit_threads(rt, visit, context);
}

/* Weak references the runtime keeps outside the heap. */
static void runtime_weak(void* data) { oti_foreign_weak(data); }

#ifndef OTIUM_NATIVE
oti_function* oti_closure_fn(ot_state* rt, ot_value closure) {
  return rt->functions[oti_closure_function(closure)];
}
#endif

ot_value oti_alloc_slow(ot_state* rt, uint32_t kind, uint32_t fields, size_t bytes) {
  if (!oti_host_entry(rt)) return 0;
  if (rt->interrupt_flag && *rt->interrupt_flag && !ot_poll_interrupt(rt)) return 0;
  size_t collections = rt->heap.collections;
  if (rt->stress_gc) oti_heap_collect(&rt->heap);
  ot_value v = oti_heap_alloc(&rt->heap, kind, fields, bytes);
  if (rt->stress_gc) oti_heap_set_ready(&rt->heap, rt->heap.used);
  if (rt->heap.collections != collections) {
    oti_foreign_collect(rt);
    if (rt->stack_stale > rt->sp) rt->stack_stale = rt->sp;
  }
  if (!v) oti_error(rt, "managed heap exhausted");
  return v;
}

/* --- The index of symbol and keyword constants ------------------------------ */

static size_t text_hash(unsigned kind, uint64_t id, const char* text, size_t n) {
  uint64_t h = 1469598103934665603ull ^ kind ^ (id * 0x9e3779b97f4a7c15ull);
  for (size_t i = 0; i < n; i++) h = (h ^ (unsigned char)text[i]) * 1099511628211ull;
  return (size_t)(h ^ (h >> 29));
}

/* The kind and gensym serial a constant is indexed by, or false when it
 * isn't a symbol or keyword. */
static bool text_key(ot_value v, unsigned* kind, uint64_t* id) {
  if (oti_kind(v, K_SYMBOL)) {
    *kind = K_SYMBOL;
    *id = oti_symbol_id(v);
    return true;
  }
  *kind = K_KEYWORD;
  *id = 0;
  return oti_kind(v, K_KEYWORD);
}

static bool text_matches(ot_value v, unsigned kind, uint64_t id, const char* text, size_t n) {
  if (!oti_kind(v, kind) || (kind == K_SYMBOL && oti_symbol_id(v) != id)) return false;
  return oti_bytes_length(v) == n && !memcmp(oti_bytes_data(v), text, n);
}

static uint32_t text_find(ot_state* rt, unsigned kind, uint64_t id, const char* text, size_t n) {
  if (!rt->text_slot_count) return UINT32_MAX;
  size_t mask = rt->text_slot_count - 1;
  for (size_t s = text_hash(kind, id, text, n) & mask; rt->text_slots[s]; s = (s + 1) & mask) {
    uint32_t i = rt->text_slots[s] - 1;
    if (i < rt->constant_count && rt->constant_state[i] &&
        text_matches(rt->constants[i], kind, id, text, n))
      return i;
  }
  return UINT32_MAX;
}

ot_value oti_text_constant(ot_state* rt, unsigned kind, uint64_t id, const char* text, size_t n) {
  uint32_t i = text_find(rt, kind, id, text, n);
  return i == UINT32_MAX ? 0 : rt->constants[i];
}

static void text_place(ot_state* rt, uint32_t index) {
  unsigned kind;
  uint64_t id;
  ot_value v = rt->constants[index];
  text_key(v, &kind, &id);
  size_t mask = rt->text_slot_count - 1;
  size_t s = text_hash(kind, id, (const char*)oti_bytes_data(v), oti_bytes_length(v)) & mask;
  while (rt->text_slots[s]) s = (s + 1) & mask;
  rt->text_slots[s] = index + 1;
  rt->text_used++;
}

/* Index the constant at index when it's a symbol or keyword that no other
 * constant already stands for. */
static bool text_index(ot_state* rt, uint32_t index) {
  unsigned kind;
  uint64_t id;
  ot_value v = rt->constants[index];
  if (!text_key(v, &kind, &id)) return true;
  if (text_find(rt, kind, id, (const char*)oti_bytes_data(v), oti_bytes_length(v)) != UINT32_MAX)
    return true;
  if ((rt->text_used + 1) * 2 > rt->text_slot_count) {
    size_t old_count = rt->text_slot_count, count = old_count ? old_count * 2 : 1024;
    uint32_t *old = rt->text_slots, *slots = calloc(count, sizeof(uint32_t));
    if (!slots) return oti_error(rt, "out of host memory");
    rt->text_slots = slots;
    rt->text_slot_count = count;
    rt->text_used = 0;
    for (size_t s = 0; s < old_count; s++)
      if (old[s]) text_place(rt, old[s] - 1);
    free(old);
  }
  text_place(rt, index);
  return true;
}

bool oti_reindex_text_constants(ot_state* rt) {
  if (rt->text_slot_count) memset(rt->text_slots, 0, rt->text_slot_count * sizeof(uint32_t));
  rt->text_used = 0;
  for (size_t i = 0; i < rt->constant_count; i++)
    if (rt->constant_state[i] && !text_index(rt, (uint32_t)i)) return false;
  return true;
}

uint32_t oti_constant(ot_state* rt, ot_value value) {
  unsigned kind;
  uint64_t id;
  bool text = text_key(value, &kind, &id);
  uint32_t found =
      text ? text_find(rt, kind, id, (const char*)oti_bytes_data(value), oti_bytes_length(value))
           : UINT32_MAX;
  if (found != UINT32_MAX && rt->constants[found] == value) return found;
  /* Every symbol and keyword constant is indexed, by its text if not
   * itself, so only another kind of value, or a second constant with the
   * same text, needs the search. */
  if (!text || found != UINT32_MAX)
    for (size_t i = 0; i < rt->constant_count; i++)
      if (rt->constant_state[i] && rt->constants[i] == value) return (uint32_t)i;
  uint32_t index = oti_new_constant(rt, value);
  if (index != UINT32_MAX && text && !text_index(rt, index)) return UINT32_MAX;
  return index;
}

uint32_t oti_literal_constant(ot_state* rt, ot_value value) {
  bool text = oti_kind(value, K_SYMBOL) || oti_kind(value, K_KEYWORD);
  return text ? oti_constant(rt, value) : oti_new_constant(rt, value);
}

uint32_t oti_new_constant(ot_state* rt, ot_value value) {
  size_t index = rt->constant_free;
  while (index < rt->constant_count && rt->constant_state[index]) index++;
#ifdef OTIUM_NATIVE
  /* The reservation can't grow. */
  if (index >= OTI_CONSTANT_RESERVE) {
    oti_error(rt, "too many constants");
    return UINT32_MAX;
  }
#endif
  if (index >= UINT32_MAX ||
      !oti_grow(rt, (void**)&rt->constants, &rt->constant_capacity, index + 1, sizeof(ot_value)))
    return UINT32_MAX;
  rt->constant_roots.slots = rt->constants;
  if (!oti_grow(rt, (void**)&rt->constant_state, &rt->constant_state_capacity, index + 1, 1))
    return UINT32_MAX;
  if (index == rt->constant_count) rt->constant_count++;
  rt->constant_state[index] = 1;
  rt->constants[index] = value;
  rt->constant_free = index + 1;
  rt->constant_roots.count = rt->constant_count;
  return (uint32_t)index;
}

uint32_t oti_namespace(ot_state* rt, const char* name, size_t length) {
  for (size_t i = 0; i < rt->namespace_count; i++)
    if (strlen(rt->namespaces[i]) == length && !memcmp(rt->namespaces[i], name, length))
      return (uint32_t)i;
  if (rt->namespace_count >= UINT32_MAX ||
      !oti_grow(rt, (void**)&rt->namespaces, &rt->namespace_capacity, rt->namespace_count + 1,
                sizeof(char*)))
    return UINT32_MAX;
  char* copy = oti_strndup(rt, name, length);
  if (!copy) return UINT32_MAX;
  uint32_t id = (uint32_t)rt->namespace_count++;
  rt->namespaces[id] = copy;
  return id;
}

static size_t global_hash(uint32_t space, const char* name, size_t length) {
  return text_hash(0, space + 1, name, length);
}

uint32_t oti_own_global(ot_state* rt, uint32_t space, const char* name, size_t length) {
  if (!rt->global_slot_count) return UINT32_MAX;
  size_t mask = rt->global_slot_count - 1;
  for (size_t s = global_hash(space, name, length) & mask; rt->global_slots[s];
       s = (s + 1) & mask) {
    const oti_global_info* info = &rt->global_info[rt->global_slots[s] - 1];
    if (info->space == space && info->length == length && !memcmp(info->name, name, length))
      return rt->global_slots[s] - 1;
  }
  return UINT32_MAX;
}

static void global_place(ot_state* rt, uint32_t index) {
  const oti_global_info* info = &rt->global_info[index];
  size_t mask = rt->global_slot_count - 1;
  size_t s = global_hash(info->space, info->name, info->length) & mask;
  while (rt->global_slots[s]) s = (s + 1) & mask;
  rt->global_slots[s] = index + 1;
}

/* Index the global just added at index. */
static bool global_index(ot_state* rt, uint32_t index) {
  if (rt->global_count * 2 > rt->global_slot_count) {
    size_t count = rt->global_slot_count ? rt->global_slot_count * 2 : 4096;
    uint32_t* slots = calloc(count, sizeof(uint32_t));
    if (!slots) return oti_error(rt, "out of host memory");
    free(rt->global_slots);
    rt->global_slots = slots;
    rt->global_slot_count = count;
    for (uint32_t i = 0; i < index; i++) global_place(rt, i);
  }
  global_place(rt, index);
  return true;
}

static uint32_t namespace_global(ot_state* rt, uint32_t space, const char* name, size_t length) {
  uint32_t existing = oti_own_global(rt, space, name, length);
  if (existing != UINT32_MAX) return existing;
  if (rt->global_count >= UINT32_MAX || !oti_grow(rt, (void**)&rt->globals, &rt->global_capacity,
                                                  rt->global_count + 1, sizeof(oti_cell))) {
    oti_error(rt, "too many globals");
    return UINT32_MAX;
  }
  if (!oti_grow(rt, (void**)&rt->global_info, &rt->global_info_capacity, rt->global_count + 1,
                sizeof(oti_global_info)))
    return UINT32_MAX;
  char* copy = oti_strndup(rt, name, length);
  if (!copy) return UINT32_MAX;
  uint32_t index = (uint32_t)rt->global_count++;
  rt->global_info[index] =
      (oti_global_info){.name = copy, .doc = OT_NIL, .space = space, .length = (uint32_t)length};
  if (!global_index(rt, index)) return UINT32_MAX;
  oti_set_global(rt, index, oti_unbound_marker(index));
  return index;
}

uint32_t oti_global(ot_state* rt, const char* name, size_t length) {
  if (oti_import_global(rt, name, length) != UINT32_MAX) {
    oti_coded_errorf(rt, "E0207", "definition of `%.*s` would replace an import", (int)length,
                     name);
    return UINT32_MAX;
  }
  return namespace_global(rt, rt->current_namespace, name, length);
}

uint32_t oti_binding_global(ot_state* rt, uint32_t space, const char* name, size_t length,
                            bool create) {
  uint32_t index = oti_own_global(rt, space, name, length);
  if (index != UINT32_MAX) return index;
  index = oti_import_global_in(rt, space, name, length);
  if (index != UINT32_MAX) return index;
  index = oti_own_global(rt, 0, name, length);
  if (index != UINT32_MAX && !oti_unbound(oti_global_value(rt, index))) return index;
  return create ? namespace_global(rt, space, name, length) : UINT32_MAX;
}

/* ns/name: a var of that namespace or one it refers, so a misspelled
 * qualified name is unbound rather than core's. otium.generic has no vars
 * of its own and names core's. */
static uint32_t qualified_global(ot_state* rt, uint32_t space, const char* name, size_t length,
                                 bool create) {
  if (!strcmp(rt->namespaces[space], "otium.generic"))
    return oti_binding_global(rt, space, name, length, create);
  uint32_t index = oti_own_global(rt, space, name, length);
  if (index != UINT32_MAX) return index;
  index = oti_import_global_in(rt, space, name, length);
  if (index != UINT32_MAX) return index;
  return create ? namespace_global(rt, space, name, length) : UINT32_MAX;
}

static uint32_t resolve_global(ot_state* rt, const char* name, size_t length, bool create) {
  uint32_t local = oti_own_global(rt, rt->current_namespace, name, length);
  if (local != UINT32_MAX) return local;
  uint32_t imported = oti_import_global(rt, name, length);
  if (imported != UINT32_MAX) return imported;
  /* A local name containing a slash takes precedence over qualification. */
  const char* slash = memchr(name, '/', length);
  if (slash && slash != name && slash + 1 < name + length) {
    size_t prefix = (size_t)(slash - name);
    uint32_t alias = oti_alias_namespace(rt, name, prefix);
    if (alias != UINT32_MAX)
      return qualified_global(rt, alias, slash + 1, length - prefix - 1, create);
    for (size_t i = 0; i < rt->namespace_count; i++)
      if (strlen(rt->namespaces[i]) == prefix && !memcmp(rt->namespaces[i], name, prefix))
        return qualified_global(rt, (uint32_t)i, slash + 1, length - prefix - 1, create);
  }
  /* Core's public vars, looked up live so core definitions added later are
   * seen; its private ones only qualified. */
  uint32_t core = oti_own_global(rt, 0, name, length);
  if (core != UINT32_MAX && !oti_unbound(oti_global_value(rt, core)) &&
      !rt->global_info[core].is_private)
    return core;
  return create ? oti_global(rt, name, length) : UINT32_MAX;
}

uint32_t oti_lookup_global(ot_state* rt, const char* name, size_t length) {
  return resolve_global(rt, name, length, false);
}

uint32_t oti_resolve_global(ot_state* rt, const char* name, size_t length) {
  return resolve_global(rt, name, length, true);
}

ot_value oti_bytes_alloc(ot_state* rt, uint32_t kind, size_t length) {
  size_t extra = kind == K_BYTEVECTOR ? 0 : 1 + (kind == K_SYMBOL ? sizeof(uint64_t) : 0);
  if (length > UINT32_MAX - sizeof(size_t) - extra - 32)
    return oti_fail(rt, kind == K_BYTEVECTOR ? "bytevector too large" : "text too large");
  ot_value v = oti_alloc(rt, kind, 0, sizeof(size_t) + length + extra);
  if (v) oti_as_bytes(v)->length = length;
  return v;
}

ot_value oti_text(ot_state* rt, uint32_t kind, const char* text, size_t length) {
  ot_value v = oti_bytes_alloc(rt, kind, length);
  if (v) memcpy(oti_as_bytes(v)->bytes, text, length);
  return v;
}

ot_value oti_text_from(ot_state* rt, uint32_t kind, ot_value source, size_t start, size_t length) {
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, &source, 1);
  ot_value v = oti_bytes_alloc(rt, kind, length);
  oti_roots_pop(&rt->heap, &roots);
  if (v && length) {
    const unsigned char* bytes = oti_kind(source, K_BUFFER_DATA) ? oti_as_buffer_data(source)->bytes
                                                                 : oti_as_bytes(source)->bytes;
    memcpy(oti_as_bytes(v)->bytes, bytes + start, length);
  }
  return v;
}

/* Join the parts in buffer, or in a malloc when they don't fit, and make
 * text from the copy, which allocating can't move. */
static ot_value join(ot_state* rt, uint32_t kind, const oti_span* parts, size_t count,
                     bool intern) {
  size_t length = 0;
  for (size_t i = 0; i < count; i++) {
    if (parts[i].length > SIZE_MAX / 2 - length) return oti_fail(rt, "text too large");
    length += parts[i].length;
  }
  char buffer[256];
  char* joined = length <= sizeof(buffer) ? buffer : malloc(length);
  if (!joined) return oti_fail(rt, "out of host memory");
  for (size_t i = 0, at = 0; i < count; at += parts[i].length, i++)
    if (parts[i].length) memcpy(joined + at, parts[i].bytes, parts[i].length);
  ot_value v = intern ? oti_intern(rt, kind, joined, length) : oti_text(rt, kind, joined, length);
  if (joined != buffer) free(joined);
  return v;
}

ot_value oti_text_join(ot_state* rt, uint32_t kind, const oti_span* parts, size_t count) {
  return join(rt, kind, parts, count, false);
}

ot_value oti_intern_join(ot_state* rt, uint32_t kind, const oti_span* parts, size_t count) {
  return join(rt, kind, parts, count, true);
}

ot_value oti_float(ot_state* rt, double number) {
  ot_value v = oti_alloc(rt, K_FLOAT, 0, sizeof(double));
  if (v) oti_as_float(v)->value = number;
  return v;
}

#ifdef OTIUM_NATIVE
/* Native code reads global cells and constants at fixed offsets from the
 * state, so the state and both tables share one reservation, which the
 * system commits as it is touched. */
static ot_state* allocate_state(void) {
  void* p = mmap(NULL, OTI_STATE_RESERVATION, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (p == MAP_FAILED) return NULL;
  ot_state* rt = p;
  rt->globals = (oti_cell*)((unsigned char*)p + OTI_CELLS_OFFSET);
  rt->global_capacity = OTI_CELL_RESERVE;
  rt->constants = (ot_value*)((unsigned char*)p + OTI_CONSTANTS_OFFSET);
  rt->constant_capacity = OTI_CONSTANT_RESERVE;
  return rt;
}

static void free_state(ot_state* rt) { munmap(rt, OTI_STATE_RESERVATION); }
#else
static ot_state* allocate_state(void) { return calloc(1, sizeof(ot_state)); }

static void free_state(ot_state* rt) {
  free(rt->constants);
  free(rt->globals);
  free(rt);
}
#endif

ot_state* ot_create(size_t bytes, size_t stack_limit) {
  ot_state* rt = allocate_state();
  if (!rt) return NULL;
  rt->wake_pipe[0] = rt->wake_pipe[1] = -1;
#ifndef OTIUM_FREESTANDING
  if (pipe(rt->wake_pipe)) {
    free_state(rt);
    return NULL;
  }
  for (size_t i = 0; i < 2; i++) {
    if (fcntl(rt->wake_pipe[i], F_SETFL, O_NONBLOCK) < 0 ||
        fcntl(rt->wake_pipe[i], F_SETFD, FD_CLOEXEC) < 0) {
      close(rt->wake_pipe[0]);
      close(rt->wake_pipe[1]);
      free_state(rt);
      return NULL;
    }
  }
#endif
  if (!oti_heap_init(&rt->heap, bytes)) {
#ifndef OTIUM_FREESTANDING
    close(rt->wake_pipe[0]);
    close(rt->wake_pipe[1]);
#endif
    free_state(rt);
    return NULL;
  }
  oti_roots_push(&rt->heap, &rt->open_port_roots, NULL, 0);
  for (size_t i = 0; i < 3; i++) rt->standard_ports[i] = OT_NIL;
  oti_roots_push(&rt->heap, &rt->standard_port_roots, rt->standard_ports, 3);
  rt->process_values[0] = OT_EMPTY;
  rt->process_values[1] = OT_NIL;
  oti_roots_push(&rt->heap, &rt->process_roots, rt->process_values, 2);
  rt->stack_limit = stack_limit;
  rt->frame_limit = SIZE_MAX;
  rt->interrupt_flag = &rt->interrupt_word;
  const char* verify = getenv("OTIUM_GC_VERIFY");
  rt->heap.verify = verify && *verify && strcmp(verify, "0");
  rt->required_namespace = UINT32_MAX;
  rt->interrupt_handler = rt->load_hook = UINT32_MAX;
  rt->heap.hook = visit_roots;
  rt->heap.weak = runtime_weak;
  rt->heap.hook_data = rt;
  oti_roots_push(&rt->heap, &rt->constant_roots, NULL, 0);
  rt->restart_transfer[0] = rt->restart_transfer[1] = OT_NIL;
  rt->condition_values[0] = rt->pending_output = OT_NIL;
  oti_clear_error(rt);
  for (size_t i = 0; i < C_COUNT; i++) rt->classes[i] = OT_NIL;
  oti_roots_push(&rt->heap, &rt->class_roots, rt->classes, C_COUNT);
  if (oti_namespace(rt, "otium.core", 10) == UINT32_MAX || !oti_builtins(rt) ||
      !oti_foreign_init(rt)) {
    ot_destroy(rt);
    return NULL;
  }
  rt->current_namespace = oti_namespace(rt, "user", 4);
  if (rt->current_namespace == UINT32_MAX) {
    ot_destroy(rt);
    return NULL;
  }
  rt->permanent_constants = rt->constant_count;
  return rt;
}

bool ot_use_native(ot_state* rt) {
  if (!oti_host_entry(rt)) return false;
#ifdef OTIUM_NATIVE
  if (rt->native_mode) return true;
  if (rt->shared_expander || rt->frame_count)
    return oti_error(rt, "too late to switch to native code");
  return oti_native_init(rt);
#else
  return oti_error(rt, "native code is not available in this build");
#endif
}

bool ot_set_heap_limit(ot_state* rt, size_t bytes) {
  if (!oti_host_entry(rt)) return false;
  return oti_heap_set_limit(&rt->heap, bytes) ||
         oti_error(rt, "heap limit is below capacity or exceeds addressable size");
}

void oti_exec_free(ot_state* rt, oti_exec* x) {
#ifdef OTIUM_NATIVE
  oti_native_stack_free(rt, &x->native);
#else
  (void)rt;
#endif
  free(x->stack);
  free(x->frames);
  free(x->handlers);
  free(x->handler_previous);
  free(x->restarts);
  free(x->restart_scopes);
  free(x->cleanups);
  free(x->cleanup_states);
  free(x->params);
  free(x->tries);
  free(x->native.args);
  for (size_t i = 0; i < x->unwind_count; i++) oti_release_error(&x->unwinds[i].pending.error);
  free(x->unwinds);
  oti_release_error(&x->error);
}

void ot_destroy(ot_state* rt) {
  if (!rt || !oti_host_entry(rt)) return;
  oti_ports_destroy(rt);
  oti_clear_error(rt);
  oti_foreign_destroy(rt);
  oti_modules_destroy(rt);
  oti_natives_destroy(rt);
  oti_threads_destroy(rt);
#ifndef OTIUM_FREESTANDING
  close(rt->wake_pipe[0]);
  close(rt->wake_pipe[1]);
#endif
  /* Before oti_native_destroy, which unmaps the native stacks. */
  oti_exec_free(rt, &rt->exec);
  oti_boot_destroy(rt);
#ifdef OTIUM_NATIVE
  oti_native_destroy(rt);
#endif
  for (size_t i = 0; i < rt->function_count; i++) {
    oti_function* f = rt->functions[i];
    oti_free_function(f);
  }
  for (size_t i = 0; i < rt->global_count; i++) free(rt->global_info[i].name);
  free(rt->global_info);
  for (size_t i = 0; i < rt->namespace_count; i++) free(rt->namespaces[i]);
  free(rt->namespaces);
  for (size_t i = 0; i < rt->source_count; i++) free(rt->sources[i]);
  free(rt->sources);
  free(rt->host_path);
  free(rt->functions);
  free(rt->open_ports);
  free(rt->constant_state);
  free(rt->text_slots);
  free(rt->global_slots);
  oti_heap_destroy(&rt->heap);
  free_state(rt);
}

/* Start over with no dynamic state, as a call from the host does. */
static void reset_execution(ot_state* rt) {
  oti_clear_pending(rt);
  rt->try_count = 0;
  oti_restore_cleanups(rt, 0);
  oti_return_to(rt, &(oti_try_frame){0});
}

void oti_document(ot_state* rt, uint32_t cell, ot_value doc) {
  rt->global_info[cell].doc = oti_kind(doc, K_STRING) ? doc : OT_NIL;
}

static bool load_boot(ot_state* rt);

/* What compiling a form may use beyond the program's own limits: the
 * compiler runs in the program's VM, but its stack and frames aren't the
 * program's, so they don't count against its limits or its statistics. */
#define OTI_COMPILER_STACK ((size_t)256 * 1024)
#define OTI_COMPILER_FRAMES ((size_t)16 * 1024)

typedef struct {
  size_t stack_limit, frame_limit, max_frames;
} oti_program_limits;

static oti_program_limits compiler_limits(ot_state* rt) {
  oti_program_limits saved = {rt->stack_limit, rt->frame_limit, rt->max_frames};
  if (rt->stack_limit < rt->sp + OTI_COMPILER_STACK) rt->stack_limit = rt->sp + OTI_COMPILER_STACK;
  if (rt->frame_limit < rt->frame_count + OTI_COMPILER_FRAMES)
    rt->frame_limit = rt->frame_count + OTI_COMPILER_FRAMES;
  return saved;
}

static void program_limits(ot_state* rt, oti_program_limits saved) {
  rt->stack_limit = saved.stack_limit;
  rt->stack_room = rt->stack_capacity < rt->stack_limit ? rt->stack_capacity : rt->stack_limit;
  rt->frame_limit = saved.frame_limit;
  /* The call fast path relies on frame_capacity never exceeding frame_limit. */
  if (rt->frame_capacity > rt->frame_limit) rt->frame_capacity = rt->frame_limit;
  rt->max_frames = saved.max_frames;
}

/* Load the boot file, if this runtime hasn't, as anything evaluated first
 * needs: a host that never loaded the core library hasn't. */
static bool booted(ot_state* rt) {
  if (rt->boot) return true;
  uint32_t saved = rt->current_namespace;
  oti_program_limits limits = compiler_limits(rt);
  bool ok = load_boot(rt);
  program_limits(rt, limits);
  rt->current_namespace = saved;
  return ok;
}

/* The function name of a module in the boot file, loading the module on
 * first use, or 0. */
static ot_value boot_function(ot_state* rt, const char* module, const char* name) {
  /* A host that never loaded the core library hasn't loaded the boot file. */
  if (!booted(rt)) return 0;
  uint32_t space = oti_namespace(rt, module, strlen(module));
  if (space == UINT32_MAX) return 0;
  uint32_t cell = oti_binding_global(rt, space, name, strlen(name), false);
  if (cell == UINT32_MAX || oti_unbound(oti_global_value(rt, cell))) {
    if (!oti_load_module(rt, space, false)) return 0;
    cell = oti_binding_global(rt, space, name, strlen(name), false);
    if (cell == UINT32_MAX || oti_unbound(oti_global_value(rt, cell)))
      return oti_fail(rt, "the compiler is not available");
  }
  return oti_global_value(rt, cell);
}

/* Call a compiler function with form, outside the program's limits. */
static ot_value call_compiler(ot_state* rt, ot_value function, ot_value form) {
  if (!function) return 0;
  size_t base = rt->sp;
  oti_push(rt, function);
  ot_value args = oti_cons(rt, form, OT_EMPTY);
  rt->sp = base;
  if (!args) return 0;
  oti_program_limits saved = compiler_limits(rt);
  ot_value result = oti_call_list(rt, rt->stack[base], args);
  program_limits(rt, saved);
  return result;
}

ot_value oti_compile_form(ot_state* rt, ot_value form) {
  size_t base = rt->sp;
  if (!oti_push(rt, form)) return 0;
  ot_value install = boot_function(
      rt, rt->native_mode ? "otium.compiler" : "otium.compiler.bytecode", "install-top");
  bool compiling = rt->compiling;
  rt->compiling = true;
  ot_value thunk = call_compiler(rt, install, rt->stack[base]);
  rt->compiling = compiling;
  rt->sp = base;
  return thunk;
}

ot_value oti_expand_form(ot_state* rt, ot_value form) {
  uint32_t expander = oti_binding_global(rt, 0, "*expander*", 10, false);
  if (expander == UINT32_MAX) return oti_fail(rt, "the expander is not available");
  bool expanding = rt->expanding;
  if (!expanding) rt->expansion_calls = 0;
  rt->expanding = true;
  ot_value expanded = call_compiler(rt, oti_global_value(rt, expander), form);
  rt->expanding = expanding;
  size_t offset;
  /* Forms made by macros keep the place of the call. */
  if (expanded && oti_kind(expanded, K_PAIR) && !oti_pair_offset(expanded, &offset)) {
    size_t base = rt->sp;
    if (!oti_push(rt, expanded)) return 0;
    ot_value located = oti_alloc(rt, K_PAIR, 2, OTI_LOCATED_PAIR_BYTES);
    rt->sp = base;
    if (!located) return 0;
    oti_as_pair(located)->car = oti_car(rt->stack[base]);
    oti_as_pair(located)->cdr = oti_cdr(rt->stack[base]);
    oti_pair_set_offset(located, rt->form_offset);
    return located;
  }
  return expanded;
}

/* Evaluate a form with otium.compiler.toplevel. */
ot_value oti_evaluate_form(ot_state* rt, ot_value form) {
  size_t base = rt->sp;
  oti_push(rt, form);
  oti_push(rt, boot_function(rt, "otium.compiler.toplevel", "evaluate"));
  ot_value args = oti_failed(rt) ? 0 : oti_cons(rt, rt->stack[base], OT_EMPTY);
  ot_value result = args ? oti_call_list(rt, rt->stack[base + 1], args) : 0;
  rt->sp = base;
  return result;
}

/* Evaluate the form at offset in the current source, as data or, from a
 * reader, as syntax. */
static bool evaluate_top(ot_state* rt, ot_value form, const oti_ast* syntax, size_t offset,
                         ot_value* result) {
  bool nested = rt->frame_count || rt->compiling || rt->evaluating || rt->eval_depth;
  size_t base = nested ? rt->sp : 0, outer = rt->form_offset;
  rt->sp = base;
  /* Only a host's text is evaluated from idle, and form is 0 then. */
  if (!nested && (form || !oti_reclaim(rt))) return false;
  bool evaluating = rt->evaluating;
  rt->evaluating = true;
  rt->form_offset = offset;
  if (syntax) form = oti_ast_datum(rt, syntax, true);
  *result = form ? oti_evaluate_form(rt, form) : 0;
  if (!*result) oti_locate_error(rt, rt->form_offset);
  rt->form_offset = outer;
  rt->evaluating = evaluating;
  rt->sp = base;
  return *result && oti_push(rt, *result);
}

ot_value oti_eval_value(ot_state* rt, ot_value value) {
  if (rt->eval_depth >= 128) return oti_fail(rt, "eval nesting limit exceeded");
  rt->eval_depth++;
  uint32_t source_id = rt->source;
  rt->source = OTI_NO_SOURCE;
  size_t base = rt->sp, frames = rt->frame_count, tries = rt->try_count;
  size_t restarts = rt->restart_scope_count, cleanups = rt->cleanup_count;
  ot_value result = 0;
  if (!evaluate_top(rt, value, NULL, 0, &result)) result = 0;
  rt->sp = base;
  rt->frame_count = frames;
  rt->try_count = tries;
  oti_restore_restarts(rt, restarts);
  oti_restore_cleanups(rt, cleanups);
  rt->source = source_id;
  rt->eval_depth--;
  return result;
}

#ifndef OTIUM_FREESTANDING
static int source_open(ot_state* rt, const char* path, intptr_t* handle) {
  (void)rt;
  FILE* file = fopen(path, "rb");
  *handle = (intptr_t)file;
  return file ? 0 : errno ? errno : EIO;
}

static long source_read(ot_state* rt, intptr_t handle, char* bytes, size_t length) {
  (void)rt;
  size_t got = fread(bytes, 1, length, (FILE*)handle);
  return ferror((FILE*)handle) ? -EIO : (long)got;
}

static void source_close(ot_state* rt, intptr_t handle) {
  (void)rt;
  fclose((FILE*)handle);
}
#else
/* Without an operating system, source files come from the I/O host. */
static int source_open(ot_state* rt, const char* path, intptr_t* handle) {
  if (!rt->io_host_set) return ENOSYS;
  rt->host_io_active = true;
  oti_heap_set_ready(&rt->heap, rt->heap.used);
  int error = rt->io_host.open(rt->io_userdata, path, OT_IO_READ, handle);
  rt->host_io_active = rt->host_io_reentry = false;
  return error;
}

static long source_read(ot_state* rt, intptr_t handle, char* bytes, size_t length) {
  rt->host_io_active = true;
  oti_heap_set_ready(&rt->heap, rt->heap.used);
  long n = rt->io_host.read(rt->io_userdata, handle, (uint8_t*)bytes, length);
  rt->host_io_active = rt->host_io_reentry = false;
  return n > (long)length ? -EIO : n;
}

static void source_close(ot_state* rt, intptr_t handle) {
  rt->host_io_active = true;
  oti_heap_set_ready(&rt->heap, rt->heap.used);
  rt->io_host.close(rt->io_userdata, handle);
  rt->host_io_active = rt->host_io_reentry = false;
}
#endif

char* oti_read_source_file(ot_state* rt, const char* path, size_t limit, const char* what,
                           size_t* length, int* open_error) {
  intptr_t handle;
  *open_error = source_open(rt, path, &handle);
  if (*open_error) return NULL;
  char* buffer = NULL;
  size_t used = 0, capacity = 0;
  bool ok = true;
  for (;;) {
    if (used == capacity) {
      size_t next = capacity ? capacity * 2 : 4096;
      if (next > limit + 1) next = limit + 1;
      char* grown = realloc(buffer, next + 1);
      if (!grown) {
        ok = oti_error(rt, "out of host memory");
        break;
      }
      buffer = grown;
      capacity = next;
    }
    long n = source_read(rt, handle, buffer + used, capacity - used);
    if (n < 0) {
      ok = oti_errorf(rt, "cannot read %s", what);
      break;
    }
    used += (size_t)n;
    if (used > limit) {
      ok = oti_errorf(rt, "%s exceeds the source size limit", what);
      break;
    }
    if (!n) break;
  }
  source_close(rt, handle);
  if (!ok) {
    free(buffer);
    return NULL;
  }
  buffer[used] = 0;
  *length = used;
  return buffer;
}

bool ot_eval_file(ot_state* rt, const char* path) {
  if (!oti_host_entry(rt)) return false;
  size_t length;
  int error;
  char* source = oti_read_source_file(rt, path, OTI_SOURCE_LIMIT, path, &length, &error);
  if (error) return oti_errorf(rt, "%s: %s", path, strerror(error));
  ot_value ignored;
  bool ok = source && ot_set_source_path(rt, path) && ot_eval(rt, source, length, &ignored);
  free(source);
  return ok;
}

/* A process loads the compiled expander and core together, from the boot
 * file for its mode. */
static bool load_boot(ot_state* rt) {
  const char* path = getenv(rt->native_mode ? "OTIUM_BOOT" : "OTIUM_VM_BOOT");
  if (!path || !*path) path = rt->native_mode ? OTIUM_BOOT_FILE : OTIUM_VM_BOOT_FILE;
  /* The boot file can load while a module is being required, whose name its
   * own ns forms mustn't be checked against. */
  uint32_t required = rt->required_namespace;
  rt->required_namespace = UINT32_MAX;
  bool ok = oti_classes_init(rt) && oti_load_boot(rt, path);
  /* A VM compiles every form it evaluates, so it loads the compiler with the
   * boot file. */
  if (ok && !rt->native_mode) {
    uint32_t space = oti_namespace(rt, "otium.compiler.bytecode", 23);
    ok = space != UINT32_MAX && oti_load_module(rt, space, false);
  }
  rt->required_namespace = required;
  if (!ok) return false;
  rt->shared_expander = rt->core_loaded = true;
  rt->core_locked = !rt->core_unlocked;
#ifdef OTIUM_NATIVE
  /* Programs compiled ahead of time, for testing the compiler. */
  const char* program = getenv("OTIUM_FASL");
  if (program && *program && !oti_load_fasl(rt, program)) {
    oti_error_record* e = &rt->error;
    fprintf(stderr, "error: %s\n", oti_error_message(e));
    for (size_t i = 0; i < e->frame_count; i++) {
      const char* file =
          e->frames[i].source < rt->source_count ? rt->sources[e->frames[i].source] : "?";
      fprintf(stderr, "  at %s:%u %s\n", file ? file : "?", e->frames[i].offset,
              e->frames[i].name ? e->frames[i].name : "");
    }
    exit(1);
  }
#endif
  return true;
}

/* The expander and core come from the boot file, compiled. ot_load_core adds
 * the library directory, but it returns early once the boot file has loaded
 * core, so this does too. */
bool ot_load_expander(ot_state* rt, const char* directory) {
  if (!oti_host_entry(rt)) return false;
  if (rt->shared_expander) return true;
  return load_boot(rt) && ot_add_load_path(rt, directory);
}

bool ot_load_core(ot_state* rt, const char* directory) {
  if (!oti_host_entry(rt)) return false;
  return rt->core_loaded || ot_load_expander(rt, directory);
}

void ot_unlock_core(ot_state* rt) {
  rt->core_unlocked = true;
  rt->core_locked = false;
}

bool ot_eval(ot_state* rt, const char* source, size_t length, ot_value* result) {
  if (!oti_host_entry(rt)) return false;
  bool nested = rt->frame_count || rt->compiling || rt->evaluating || rt->eval_depth;
  size_t base = nested ? rt->sp : 0, frames = rt->frame_count, tries = rt->try_count;
  size_t restarts = nested ? rt->restart_scope_count : 0, cleanups = nested ? rt->cleanup_count : 0;
  if (!nested) reset_execution(rt);
  rt->sp = base;
  if (!ot_poll_interrupt(rt)) return false;
  oti_reader reader;
  oti_reader_init(&reader, source, length, OTI_SOURCE_LIMIT);
  bool ok = true;
  *result = OT_NIL;
  oti_ast* form;
  while ((form = oti_reader_next(&reader))) {
    rt->sp = base;
    if (!(ok = evaluate_top(rt, 0, form, form->offset, result))) break;
  }
  if (reader.error) oti_reader_error(rt, &reader);
  oti_reader_destroy(&reader);
  rt->frame_count = frames;
  rt->try_count = tries;
  oti_restore_restarts(rt, restarts);
  oti_restore_cleanups(rt, cleanups);
  rt->sp = base;
  if (!ok || oti_failed(rt)) return false;
  if (!oti_stack(rt, base + 1)) return false;
  rt->stack[base] = *result;
  rt->sp = base + 1;
  return true;
}

bool ot_exit_status(const ot_state* rt, int* status) {
  if (!rt->exit_pending) return false;
  *status = rt->exit_status;
  return true;
}

const char* ot_error(const ot_state* rt) {
  return rt->error.set ? oti_error_message(&rt->error) : "";
}

bool ot_call(ot_state* rt, const char* name, const ot_value* args, size_t count, ot_value* result) {
  if (!oti_host_entry(rt)) return false;
  reset_execution(rt);
  rt->frame_count = 0;
  if (!ot_poll_interrupt(rt)) return false;
  uint32_t index = resolve_global(rt, name, strlen(name), false);
  if (index == UINT32_MAX || oti_unbound(oti_global_value(rt, index)))
    return oti_error(rt, "unbound global");
  if (count >= rt->stack_limit || !oti_stack(rt, count + 1))
    return oti_error(rt, "VM stack limit exceeded");
  rt->stack[0] = oti_global_value(rt, index);
  if (count) memcpy(rt->stack + 1, args, count * sizeof(ot_value));
  rt->sp = count + 1;
  if (!oti_invoke(rt, count, result)) {
    /* What was pending stays, for the host to look at. */
    oti_restore_cleanups(rt, 0);
    oti_return_to(rt, &(oti_try_frame){0});
    rt->restart_pending = rt->signaled = false;
    rt->restart_transfer[0] = rt->restart_transfer[1] = OT_NIL;
    rt->frame_count = 0;
    return false;
  }
  return true;
}

size_t ot_error_offset(const ot_state* rt) { return rt->error.offset; }

ot_stats ot_get_stats(const ot_state* rt) {
  const oti_heap* h = &rt->heap;
  ot_stats stats = {.collections = h->collections,
                    .gc_microseconds = (size_t)(h->pause_nanoseconds / 1000),
                    .gc_longest_microseconds = (size_t)(h->longest_pause / 1000),
                    .max_frames = rt->max_frames,
                    .heap_capacity = h->capacity,
                    .heap_limit = h->limit,
                    .heap_allocated_bytes = h->allocated_bytes + (h->start ? h->used : 0),
                    .heap_copied_bytes = h->copied_bytes,
                    .heap_reclaimed_bytes = h->reclaimed_bytes,
                    .heap_used = oti_heap_used(h),
                    .heap_peak_used =
                        oti_heap_used(h) > h->peak_used ? oti_heap_used(h) : h->peak_used,
                    .heap_swept_bytes = h->swept_blocks * OTI_BLOCK,
                    .heap_live_line_bytes = h->live_lines * OTI_LINE};
  oti_foreign_stats(rt, &stats);
  return stats;
}

const char* ot_string_data(ot_value v, size_t* length) {
  if (!oti_kind(v, K_STRING)) return NULL;
  *length = oti_bytes_length(v);
  return (const char*)oti_bytes_data(v);
}

ot_form_status ot_scan_form(const char* source, size_t length, size_t start, size_t* end,
                            const char** error, size_t* error_offset) {
  oti_reader reader;
  oti_reader_init(&reader, source, length, OTI_SOURCE_LIMIT);
  reader.position = start;
  oti_ast* form = oti_reader_next(&reader);
  ot_form_status status = form                ? OT_FORM_COMPLETE
                          : !reader.error     ? OT_FORM_END
                          : reader.incomplete ? OT_FORM_INCOMPLETE
                                              : OT_FORM_ERROR;
  *end = reader.position;
  *error = reader.error;
  *error_offset = reader.error_offset;
  oti_reader_destroy(&reader);
  return status;
}

void ot_gc_stress(ot_state* rt, bool enabled) {
  rt->stress_gc = enabled;
  oti_heap_set_ready(&rt->heap, rt->heap.used);
}
