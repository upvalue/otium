#include "internal.h"
#include <stdlib.h>
#include <string.h>

/* Error locations and reports. Errors record where they happened as source
 * ids and byte offsets, without touching the managed heap; ot_report_error
 * turns them into a diagnostic table and renders it with otium.diagnostics. */

static char* copy_string(const char* s) {
  if (!s) return NULL;
  size_t n = strlen(s) + 1;
  char* copy = malloc(n);
  if (copy) memcpy(copy, s, n);
  return copy;
}

uint32_t oti_source_id(ot_state* rt, const char* path) {
  for (size_t i = 1; i < rt->source_count; i++)
    if (!strcmp(rt->sources[i], path)) return (uint32_t)i;
  size_t index = rt->source_count ? rt->source_count : 1;
  if (index >= OTI_NO_SOURCE ||
      !oti_grow(rt, (void**)&rt->sources, &rt->source_capacity, index + 1, sizeof(char*)))
    return OTI_NO_SOURCE;
  char* copy = copy_string(path);
  if (!copy) {
    oti_error(rt, "out of host memory");
    return OTI_NO_SOURCE;
  }
  rt->sources[0] = NULL;
  rt->sources[index] = copy;
  rt->source_count = index + 1;
  return (uint32_t)index;
}

void oti_error_at(ot_state* rt, size_t offset) {
  oti_error_record* e = &rt->error;
  if (!e->set || e->located || rt->source == OTI_NO_SOURCE) return;
  e->offset = offset;
  e->source = rt->source;
  e->located = true;
}

/* The offset of the form that compiled to instruction pc. */
static uint32_t point_offset(const oti_function* fn, size_t pc) {
  size_t low = 0, high = fn->point_count;
  while (high - low > 1) {
    size_t middle = low + (high - low) / 2;
    if (fn->points[middle].pc <= pc) low = middle;
    else high = middle;
  }
  return fn->point_count ? fn->points[low].offset : 0;
}

bool oti_trace_begin(ot_state* rt) {
  oti_error_record* e = &rt->error;
  if (!e->set || e->traced || rt->try_count || rt->interrupted || rt->exit_pending ||
      rt->restart_pending)
    return false;
  e->traced = true;
  return true;
}

void oti_trace_place(oti_error_record* e, uint32_t source, uint32_t offset, const char* name,
                     bool innermost_tail) {
  /* An unbound callee (E0201) fails before the tail call replaces the frame. */
  if (innermost_tail && strcmp(e->code, "E0201")) return;
  const oti_error_place* last = e->frame_count ? &e->frames[e->frame_count - 1] : NULL;
  if (last && last->source == source && last->offset == offset) return;
  e->frames[e->frame_count++] = (oti_error_place){source, offset, copy_string(name)};
}

void oti_trace_error(ot_state* rt) {
  if (!oti_trace_begin(rt)) return;
  oti_error_record* e = &rt->error;
  size_t count = 0;
  for (size_t i = rt->frame_count; i-- && count < OTI_TRACE_LIMIT;)
    if (rt->frames[i].fn->source != OTI_NO_SOURCE) count++;
  if (!count || !(e->frames = calloc(count, sizeof(oti_error_place)))) return;
  for (size_t i = rt->frame_count; i-- && e->frame_count < count;) {
    const oti_frame* frame = &rt->frames[i];
    const oti_function* fn = frame->fn;
    if (fn->source == OTI_NO_SOURCE) continue;
    size_t pc = frame->pc > fn->code ? (size_t)(frame->pc - fn->code) - 1 : 0;
    /* A builtin callee runs on its caller's frame, so only a tail call
     * instruction here means the callee's frame replaced this one. */
    unsigned op = pc < fn->count ? fn->code[pc].op : OP_COUNT;
    bool tail = i == rt->frame_count - 1 && (op == OP_TAIL_CALL || op == OP_TAIL_CALL_GLOBAL);
    oti_trace_place(e, fn->source, point_offset(fn, pc), fn->name, tail);
    /* A thread's only frame may be left out as a tail call's, so note where
     * it was too. */
    if (!e->frame_count && !e->located && e->set) {
      e->source = fn->source;
      e->offset = point_offset(fn, pc);
      e->located = true;
    }
  }
}

size_t ot_stack_trace(const ot_state* rt, ot_place* places, size_t limit) {
  size_t count = 0;
  for (size_t i = rt->frame_count; i-- && count < limit;) {
    const oti_frame* frame = &rt->frames[i];
    const oti_function* fn = frame->fn;
    if (fn->source == OTI_NO_SOURCE || fn->source >= rt->source_count) continue;
    size_t pc = frame->pc > fn->code ? (size_t)(frame->pc - fn->code) - 1 : 0;
    places[count++] = (ot_place){fn->name, rt->sources[fn->source], point_offset(fn, pc)};
  }
  return count;
}

void oti_locate_error(ot_state* rt, size_t offset) {
  oti_error_record* e = &rt->error;
  if (!e->set || rt->source == OTI_NO_SOURCE || rt->interrupted || rt->exit_pending) return;
  if (!e->frame_count && !e->located) {
    oti_error_at(rt, offset);
    return;
  }
  uint32_t where = e->frame_count ? e->frames[0].source : e->source;
  if (where == rt->source ||
      (e->reached_count && e->reached[e->reached_count - 1].source == rt->source))
    return;
  oti_error_place* grown = realloc(e->reached, (e->reached_count + 1) * sizeof(*grown));
  if (!grown) return;
  e->reached = grown;
  e->reached[e->reached_count++] = (oti_error_place){rt->source, (uint32_t)offset, NULL};
}

/* "1", "1 or 2", "1, 2, or 3" or "at least 1", for counts from min to max. */
static void arity_text(size_t min, size_t max, char* out, size_t size) {
  if (max == SIZE_MAX) {
    snprintf(out, size, "at least %zu", min);
    return;
  }
  size_t used = 0;
  for (size_t n = min; n <= max && used < size; n++) {
    const char* separator = n == min ? "" : n < max ? ", " : max - min == 1 ? " or " : ", or ";
    used += (size_t)snprintf(out + used, size - used, "%s%zu", separator, n);
  }
}

bool oti_builtin_arity_error(ot_state* rt, const char* name, size_t count, size_t min, size_t max) {
  if (oti_failed(rt)) return false;
  oti_coded_errorf(rt, "E0301", "wrong number of arguments to `%s`", name);
  char expected[96], label[160];
  arity_text(min, max, expected, sizeof(expected));
  snprintf(label, sizeof(label), "expects %s argument%s, called with %zu", expected,
           strcmp(expected, "1") ? "s" : "", count);
  rt->error.name = copy_string(name);
  rt->error.label = copy_string(label);
  return false;
}

bool oti_arity_error(ot_state* rt, const oti_function* fn, size_t argc) {
  return oti_builtin_arity_error(rt, fn->name ? fn->name : "function", argc, fn->arity,
                                 fn->rest ? SIZE_MAX : fn->arity + fn->optional);
}

bool oti_callable_error(ot_state* rt, ot_value value) {
  if (oti_failed(rt)) return false;
  oti_out out = {0};
  oti_print(rt, &out, value, true);
  const char* text = oti_out_data(&out);
  if (oti_kind(value, K_MACRO))
    oti_coded_errorf(rt, "E0302",
                     "%s is a macro and cannot be called as a function; was the call "
                     "compiled before the macro was defined?",
                     text ? text : "macro");
  else oti_coded_errorf(rt, "E0302", "%s is not callable", text ? text : "value");
  oti_out_free(&out);
  rt->error.slots[OTI_ERROR_VALUE] = value;
  rt->error.has_value = true;
  return false;
}

/* A name from another namespace is shown qualified, as it was written. */
bool oti_unbound_error(ot_state* rt, uint32_t global) {
  if (oti_failed(rt)) return false;
  const oti_global_info* info = &rt->global_info[global];
  const char* prefix = "";
  if (info->space && info->space != rt->current_namespace) {
    prefix = oti_namespace_alias(rt, rt->current_namespace, info->space);
    if (!prefix) prefix = rt->namespaces[info->space];
  }
  const char* slash = *prefix ? "/" : "";
  oti_coded_errorf(rt, "E0201", "unbound name `%s%s%s`", prefix, slash, info->name);
  size_t qualifier = strlen(prefix) + strlen(slash), n = qualifier + strlen(info->name) + 1;
  char* name = malloc(n);
  if (name) snprintf(name, n, "%s%s%s", prefix, slash, info->name);
  rt->error.name = name;
  rt->error.space = info->space;
  rt->error.qualifier = qualifier;
  return false;
}

bool oti_core_locked_error(ot_state* rt, uint32_t global) {
  return oti_coded_errorf(rt, "E0209",
                          "`%s` is in otium.core, which is locked; run with --c.unlock-core to "
                          "change it",
                          rt->global_info[global].name);
}

bool oti_accessor_locked_error(ot_state* rt, uint32_t global) {
  return oti_coded_errorf(rt, "E0210",
                          "`%s` was defined by defrecord; change the defrecord instead",
                          rt->global_info[global].name);
}

/* --- Reports --------------------------------------------------------------- */

/* Push [path offset name] for a place, with nil for a path or name that isn't
 * known. */
static bool push_place(ot_state* rt, const char* host_path, uint32_t source, size_t offset,
                       const char* name) {
  const char* path = source == 0                 ? host_path ? host_path : rt->host_path
                     : source < rt->source_count ? rt->sources[source]
                                                 : NULL;
  size_t base = rt->sp;
  oti_push(rt, path ? oti_string(rt, path) : OT_NIL);
  oti_push(rt, ot_int((intptr_t)offset));
  oti_push(rt, name ? oti_string(rt, name) : OT_NIL);
  return oti_push(rt, oti_pop_array(rt, base));
}

/* Push what the runtime knows about where e happened, as arrays of places for
 * otium.diagnostics/report: [frames located reached space qualifier]. located
 * holds one place at most, and space and qualifier are for an unbound name:
 * the number of the namespace it was looked for in, and the length of the
 * prefix it was written with. */
static bool push_where(ot_state* rt, const char* host_path, const oti_error_record* e) {
  size_t base = rt->sp;
  for (size_t i = 0; i < e->frame_count; i++)
    push_place(rt, host_path, e->frames[i].source, e->frames[i].offset, e->frames[i].name);
  oti_push(rt, oti_pop_array(rt, base));
  if (e->located) push_place(rt, host_path, e->source, e->offset, NULL);
  oti_push(rt, oti_pop_array(rt, base + 1));
  for (size_t i = 0; i < e->reached_count; i++)
    push_place(rt, host_path, e->reached[i].source, e->reached[i].offset, NULL);
  oti_push(rt, oti_pop_array(rt, base + 2));
  oti_push(rt, ot_int((intptr_t)e->space));
  oti_push(rt, ot_int((intptr_t)e->qualifier));
  return oti_push(rt, oti_pop_array(rt, base));
}

/* (%form-end source offset): where the form at a byte offset in a bytevector
 * of source ends, or nil when there isn't a whole one. */
BUILTIN(diagnostics_form_end) {
  size_t start, end, ignored;
  const char* message;
  if (!oti_kind(rt->stack[first], K_BYTEVECTOR))
    return oti_fail_type(rt, self->name, "a bytevector", rt->stack[first]);
  if (!oti_natural(rt->stack[first + 1], &start) || start > oti_bytes_length(rt->stack[first]))
    return oti_fail_type(rt, self->name, "an offset", rt->stack[first + 1]);
  ot_form_status status =
      ot_scan_form((const char*)oti_bytes_data(rt->stack[first]),
                   oti_bytes_length(rt->stack[first]), start, &end, &message, &ignored);
  return status == OT_FORM_COMPLETE ? ot_int((intptr_t)end) : OT_NIL;
}

const oti_builtin_def oti_diagnostic_builtins[] = {
    {"%form-end", 2, 2, diagnostics_form_end},
    {0},
};

/* Render the diagnostic in values[0], located by values[1], with
 * otium.diagnostics into values[2].
 * Loading and calling it reuse the VM stack from the bottom, so the values
 * are rooted where they are. */
static bool render(ot_state* rt, ot_value* values) {
  uint32_t space = rt->current_namespace;
  uint32_t module = oti_namespace(rt, "otium.diagnostics", 17);
  bool ok = module != UINT32_MAX && oti_load_module(rt, module, false);
  rt->current_namespace = space;
  ot_value result;
  ok = ok && ot_call(rt, "otium.diagnostics/report", &values[0], 2, &result) &&
       oti_kind(result, K_STRING);
  if (ok) values[2] = result;
  return ok;
}

bool ot_set_source_path(ot_state* rt, const char* path) {
  char* copy = NULL;
  if (path) {
    size_t n = strlen(path) + 1;
    if (!(copy = malloc(n))) return oti_error(rt, "out of host memory");
    memcpy(copy, path, n);
  }
  free(rt->host_path);
  rt->host_path = copy;
  return true;
}

bool ot_report_error(ot_state* rt, const char* path, FILE* out) {
  if (!rt->error.set || rt->interrupted || rt->exit_pending) return false;
  bool raised = rt->raised;
  ot_value saved[] = {rt->condition_values[0]};
  oti_roots saved_root;
  oti_roots_push(&rt->heap, &saved_root, saved, 1);
  oti_error_record e;
  oti_roots error_roots;
  oti_take_error(rt, &e, &error_roots);
  rt->raised = false;
  rt->condition_values[0] = OT_NIL;
  size_t height = rt->sp, d = height;
  ot_value condition = raised ? saved[0] : oti_condition_of(rt, &e);
  bool ok = condition && oti_kind(condition, K_TABLE) && oti_push(rt, condition) &&
            push_where(rt, path, &e);
  ot_value values[] = {ok ? rt->stack[d] : OT_NIL, ok ? rt->stack[d + 1] : OT_NIL, OT_NIL};
  oti_roots values_root;
  oti_roots_push(&rt->heap, &values_root, values, 3);
  rt->sp = height;
  char* failure = NULL;
  if (ok) {
    oti_clear_error(rt);
    ok = render(rt, values);
    if (ok) {
      size_t n;
      const char* text = oti_text_bytes(values[2], &n);
      fwrite(text, 1, n, out);
    } else if (oti_failed(rt)) failure = copy_string(ot_error(rt));
  }
  oti_roots_pop(&rt->heap, &values_root);
  if (!ok) {
    fprintf(out, "error: %s\n", oti_error_message(&e));
    if (failure) fprintf(out, "note: otium.diagnostics could not render this error: %s\n", failure);
  }
  fflush(out);
  free(failure);
  rt->sp = height;
  oti_restore_error(rt, &e, &error_roots);
  rt->raised = raised;
  rt->condition_values[0] = saved[0];
  oti_roots_pop(&rt->heap, &saved_root);
  return true;
}
