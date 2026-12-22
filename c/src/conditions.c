#include "internal.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>

static ot_value symbol(ot_state* rt, ot_value v) {
  if (oti_kind(v, K_SYMBOL)) return v;
  if (!oti_kind(v, K_KEYWORD) && !oti_kind(v, K_STRING))
    return oti_fail(rt, "condition type must be a name");
  size_t n;
  const char* s = oti_text_bytes(v, &n);
  if (oti_kind(v, K_KEYWORD)) {
    s++;
    n--;
  }
  return oti_intern(rt, K_SYMBOL, s, n);
}

static ot_value field(ot_state* rt, ot_value table, const char* name) {
  if (!oti_kind(table, K_TABLE)) return OT_NIL;
  oti_roots root;
  oti_roots_push(&rt->heap, &root, &table, 1);
  ot_value k = oti_name(rt, K_KEYWORD, name);
  ot_value result = k ? oti_table_get(rt, table, k, OT_NIL) : 0;
  oti_roots_pop(&rt->heap, &root);
  return result;
}

#include "diagnostic-catalog.inc"

const char* oti_diagnostic_message(const char* code) {
  if (code)
    for (size_t i = 0; i < sizeof(ot_diagnostic_entries) / sizeof(ot_diagnostic_entries[0]); i++)
      if (!strcmp(ot_diagnostic_entries[i].code, code)) return ot_diagnostic_entries[i].message;
  return NULL;
}

static const char* diagnostic_type(const char* code) {
  if (code)
    for (size_t i = 0; i < sizeof(ot_diagnostic_entries) / sizeof(ot_diagnostic_entries[0]); i++)
      if (!strcmp(ot_diagnostic_entries[i].code, code)) return ot_diagnostic_entries[i].type;
  return "error";
}

static ot_value message_condition(ot_state* rt, ot_value message, size_t first, size_t count,
                                  const char* code) {
  ot_value values[] = {message, OT_NIL, OT_NIL, OT_NIL, OT_NIL};
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, values, 5);
  values[1] = oti_table_new(rt);
  const char* type = diagnostic_type(code);
  values[2] = oti_intern(rt, K_SYMBOL, type, strlen(type));
  bool registered = values[2] != 0;
  if (registered && strcmp(type, "error")) {
    if (rt->condition_types == OT_NIL) {
      ot_value registry = oti_table_new(rt);
      registered = registry != 0;
      if (registered) rt->condition_types = registry;
    }
    if (registered && oti_table_get(rt, rt->condition_types, values[2], V_UNBOUND) == V_UNBOUND) {
      values[4] = oti_intern(rt, K_SYMBOL, "error", 5);
      registered = values[4] && oti_table_set(rt, rt->condition_types, values[2], values[4]);
    }
  }
  ot_value k = oti_name(rt, K_KEYWORD, ":type");
  bool ok = registered && values[1] && values[2] && k && oti_table_set(rt, values[1], k, values[2]);
  if (ok) {
    k = oti_name(rt, K_KEYWORD, ":message");
    ok = k && oti_table_set(rt, values[1], k, values[0]);
  }
  if (ok && code) {
    values[4] = oti_text(rt, K_STRING, code, strlen(code));
    k = oti_name(rt, K_KEYWORD, ":code");
    ok = values[4] && k && oti_table_set(rt, values[1], k, values[4]);
  }
  if (ok && count) {
    values[3] = oti_array_from(rt, first, count);
    k = oti_name(rt, K_KEYWORD, ":data");
    ok = values[3] && k && oti_table_set(rt, values[1], k, values[3]);
  }
  ot_value result = ok ? values[1] : 0;
  oti_roots_pop(&rt->heap, &roots);
  return result;
}

ot_value oti_condition_of(ot_state* rt, const oti_error_record* e) {
  const char* message = e->set ? e->message : "";
  ot_value live[] = {oti_text(rt, K_STRING, message, strlen(message)), OT_NIL, OT_NIL};
  if (!live[0]) return 0;
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, live, 3);
  live[0] = message_condition(rt, live[0], 0, 0, e->code[0] ? e->code : NULL);
  bool ok = live[0] != 0;
  if (ok && e->who) {
    live[1] = oti_text(rt, K_STRING, e->who, strlen(e->who));
    ot_value k = live[1] ? oti_name(rt, K_KEYWORD, ":who") : 0;
    ok = k && oti_table_set(rt, live[0], k, live[1]);
  }
  const char* names[] = {":name", ":label"};
  const char* texts[] = {e->name, e->label};
  for (size_t i = 0; ok && i < 2; i++)
    if (texts[i]) {
      live[1] = oti_text(rt, K_STRING, texts[i], strlen(texts[i]));
      ot_value k = live[1] ? oti_name(rt, K_KEYWORD, names[i]) : 0;
      ok = k && oti_table_set(rt, live[0], k, live[1]);
    }
  if (ok && e->has_value) {
    ot_value k = oti_name(rt, K_KEYWORD, ":value");
    ok = k && oti_table_set(rt, live[0], k, e->slots[OTI_ERROR_VALUE]);
  }
  if (ok && e->tag) {
    /* :data is the tag symbol and the saved values, gathered on the stack. */
    size_t base = rt->sp, n = 1 + e->data_count;
    live[1] = n <= rt->stack_limit - base && oti_stack(rt, base + n)
                  ? oti_intern(rt, K_SYMBOL, e->tag, strlen(e->tag))
                  : 0;
    ok = live[1] != 0;
    if (ok) {
      rt->stack[base] = live[1];
      for (size_t i = 0; i < e->data_count; i++) rt->stack[base + 1 + i] = e->slots[i];
      rt->sp = base + n;
      live[1] = oti_array_from(rt, base, n);
      rt->sp = base;
      ot_value k = live[1] ? oti_name(rt, K_KEYWORD, ":data") : 0;
      ok = k && oti_table_set(rt, live[0], k, live[1]);
    }
  }
  ot_value result = ok ? live[0] : 0;
  oti_roots_pop(&rt->heap, &roots);
  return result;
}

ot_value oti_error_condition(ot_state* rt) {
  if (rt->raised) return rt->condition_values[0];
  oti_error_record e;
  oti_roots roots;
  oti_take_error(rt, &e, &roots);
  ot_value condition = oti_condition_of(rt, &e);
  oti_drop_error(rt, &e, &roots);
  return condition;
}

EXPORT_BUILTIN(oti_raise) {
  ot_value condition = rt->stack[first];
  if (oti_kind(condition, K_STRING))
    condition = message_condition(rt, condition, first + 1, count - 1, NULL);
  else if (count != 1) return oti_fail(rt, "extra arguments after non-string condition");
  if (!condition) return 0;
  rt->condition_values[0] = condition;
  rt->raised = true;
  if (oti_kind(rt->stack[first], K_STRING) || oti_kind(condition, K_SYMBOL) ||
      oti_kind(condition, K_KEYWORD)) {
    const char* message = (const char*)oti_bytes_data(rt->stack[first]);
    return oti_fail(rt, message);
  }
  return oti_fail(rt, "uncaught condition");
}

BUILTIN(condition_define) {
  ot_value values[] = {OT_NIL, OT_NIL};
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, values, 2);
  ot_value result = 0;
  values[0] = symbol(rt, rt->stack[first]);
  values[1] = rt->stack[first + 1] == OT_NIL ? OT_NIL : symbol(rt, rt->stack[first + 1]);
  if (!values[0] || !values[1]) goto done;
  if (rt->condition_types == OT_NIL) {
    rt->condition_types = oti_table_new(rt);
    if (!rt->condition_types) {
      rt->condition_types = OT_NIL;
      goto done;
    }
  }
  ot_value cursor = values[1];
  while (cursor != OT_NIL) {
    if (cursor == values[0]) {
      oti_fail(rt, "condition hierarchy cycle");
      goto done;
    }
    cursor = oti_table_get(rt, rt->condition_types, cursor, OT_NIL);
  }
  if (oti_table_set(rt, rt->condition_types, values[0], values[1])) result = values[0];
done:
  oti_roots_pop(&rt->heap, &roots);
  return result;
}

BUILTIN(condition_of_type_p) {
  ot_value values[] = {OT_NIL, OT_NIL};
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, values, 2);
  ot_value result = 0;
  values[0] = field(rt, rt->stack[first], ":type");
  if (!values[0]) goto done;
  /* A condition may name its type with a keyword or string, as
   * define-condition accepts. */
  if (oti_kind(values[0], K_KEYWORD) || oti_kind(values[0], K_STRING)) {
    values[0] = symbol(rt, values[0]);
    if (!values[0]) goto done;
  }
  values[1] = symbol(rt, rt->stack[first + 1]);
  if (!values[1]) goto done;
  result = OT_FALSE;
  while (values[0] != OT_NIL) {
    if (values[0] == values[1]) {
      result = OT_TRUE;
      break;
    }
    if (rt->condition_types == OT_NIL) break;
    values[0] = oti_table_get(rt, rt->condition_types, values[0], OT_NIL);
  }
done:
  oti_roots_pop(&rt->heap, &roots);
  return result;
}

/* What handler-bind compiles to, with predicates and handlers alternating. */
BUILTIN(handlers_bind) {
  if (count % 2) return oti_fail(rt, "invalid handler bindings");
  return oti_install_handlers(rt, first, count / 2) ? OT_NIL : 0;
}

BUILTIN(handlers_unbind) {
  ot_value n = rt->stack[first];
  if (!ot_is_int(n) || ot_to_int(n) < 0 || (size_t)ot_to_int(n) > rt->handler_count)
    return oti_fail(rt, "invalid handler stack");
  oti_remove_handlers(rt, (size_t)ot_to_int(n));
  return OT_NIL;
}

const oti_builtin_def oti_condition_builtins[] = {
    {"%bind-handlers", 0, ANY, handlers_bind},
    {"%unbind-handlers", 1, 1, handlers_unbind},
    {"define-condition", 2, 2, condition_define},
    {"condition-of-type?", 2, 2, condition_of_type_p},
    {0},
};

void oti_restore_handlers(ot_state* rt, size_t count, size_t top) {
  rt->handler_count = count;
  rt->handler_top = top;
}

bool oti_install_handlers(ot_state* rt, size_t first, size_t count) {
  if (count > rt->stack_limit - rt->handler_count || count > SIZE_MAX / 2 - rt->handler_count)
    return oti_error(rt, "handler binding limit exceeded");
  size_t needed = rt->handler_count + count;
  if (!oti_grow(rt, (void**)&rt->handlers, &rt->handler_capacity, 2 * needed, sizeof(ot_value)))
    return false;
  if (!oti_grow(rt, (void**)&rt->handler_previous, &rt->handler_previous_capacity, needed,
                sizeof(size_t)))
    return false;
  for (size_t i = 0; i < count; i++) {
    size_t index = rt->handler_count++;
    rt->handlers[2 * index] = rt->stack[first + 2 * i];
    rt->handlers[2 * index + 1] = rt->stack[first + 2 * i + 1];
    rt->handler_previous[index] = rt->handler_top;
    rt->handler_top = index + 1;
  }
  return true;
}

void oti_remove_handlers(ot_state* rt, size_t count) {
  if (!count) return;
  size_t remaining = rt->handler_count - count;
  oti_restore_handlers(rt, remaining, rt->handler_previous[remaining]);
}

static bool signal_handlers(ot_state* rt, ot_value condition) {
  if (!rt->handler_top) return true;
  ot_value args = OT_NIL;
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, &condition, 1);
  args = oti_alloc(rt, K_PAIR, 2, 0);
  if (args) {
    oti_as_pair(args)->car = condition;
    oti_as_pair(args)->cdr = OT_EMPTY;
  }
  oti_roots_pop(&rt->heap, &roots);
  if (!args) {
    rt->signaled = true;
    return false;
  }
  oti_roots_push(&rt->heap, &roots, &args, 1);
  size_t visible = rt->handler_top;
  bool ok = true;
  for (size_t entry = visible; entry && ok;) {
    size_t index = entry - 1, next = rt->handler_previous[index];
    rt->handler_top = next;
    ot_value match = oti_call_list(rt, rt->handlers[2 * index], args);
    if (!match) ok = false;
    else if (oti_truth(match) && !oti_call_list(rt, rt->handlers[2 * index + 1], args)) ok = false;
    entry = next;
  }
  rt->handler_top = visible;
  oti_roots_pop(&rt->heap, &roots);
  return ok;
}

EXPORT_BUILTIN(oti_signal) {
  ot_value condition = rt->stack[first];
  if (oti_kind(condition, K_STRING))
    condition = message_condition(rt, condition, first + 1, count - 1, NULL);
  else if (count != 1) return oti_fail(rt, "extra arguments after non-string condition");
  return condition && signal_handlers(rt, condition) ? OT_NIL : 0;
}

/* Offer an error before unwinding. A handler's error replaces the original;
 * a normally returning handler leaves the original condition pending. */
void oti_signal_error(ot_state* rt) {
  bool raised = rt->raised;
  oti_error_record saved;
  oti_roots saved_roots;
  oti_take_error(rt, &saved, &saved_roots);
  ot_value condition = raised ? rt->condition_values[0] : oti_condition_of(rt, &saved);
  if (!condition) {
    oti_drop_error(rt, &saved, &saved_roots);
    rt->signaled = true;
    return;
  }
  oti_roots root;
  oti_roots_push(&rt->heap, &root, &condition, 1);
  rt->raised = false;
  rt->condition_values[0] = OT_NIL;
  rt->signaled = false;
  bool resume = signal_handlers(rt, condition);
  oti_roots_pop(&rt->heap, &root);
  if (resume) {
    /* The condition already carries the code. */
    oti_restore_error(rt, &saved, &saved_roots);
    rt->error.code[0] = 0;
    rt->condition_values[0] = condition;
    rt->raised = true;
    rt->signaled = true;
  } else oti_drop_error(rt, &saved, &saved_roots);
}

/* Raise a condition of type with message and the count fields that follow in
 * fields: key and value pairs, the values from the stack at base, which this
 * pops. */
static ot_value raise_with(ot_state* rt, const char* type, const char* message, size_t base,
                           size_t count, const char* const* keys) {
  size_t table = rt->sp;
  ot_value text = oti_failed(rt) ? 0 : oti_string(rt, message);
  bool ok = text && oti_push(rt, message_condition(rt, text, 0, 0, NULL)) &&
            oti_push(rt, oti_name(rt, K_SYMBOL, type)) && oti_pop_field(rt, table, ":type");
  for (size_t i = 0; ok && i < count; i++)
    ok = oti_push(rt, rt->stack[base + i]) && oti_pop_field(rt, table, keys[i]);
  if (ok) {
    rt->condition_values[0] = rt->stack[table];
    rt->raised = true;
    oti_error(rt, message);
  }
  rt->sp = base;
  return 0;
}

ot_value oti_decode_error(ot_state* rt, size_t position) {
  size_t base = rt->sp;
  oti_push(rt, ot_int((intptr_t)position));
  return raise_with(rt, "decode-error", "invalid UTF-8", base, 1, (const char*[]){":position"});
}

ot_value oti_io_error(ot_state* rt, const char* reason) {
  size_t base = rt->sp;
  oti_push(rt, oti_name(rt, K_KEYWORD, reason));
  return raise_with(rt, "io-error", "port operation failed", base, 1, (const char*[]){":reason"});
}

ot_value oti_file_error(ot_state* rt, const char* op, ot_value path, int error) {
  const char* reason = error == ENOENT                     ? ":not-found"
                       : error == EEXIST                   ? ":exists"
                       : error == EACCES || error == EPERM ? ":permission"
                       : error == EISDIR                   ? ":is-directory"
                       : error == ENOTDIR                  ? ":not-directory"
                       : error == ENOSPC                   ? ":no-space"
                                                           : ":other";
  size_t base = rt->sp;
  const char* detail = strerror(error);
  oti_push(rt, path);
  oti_push(rt, oti_name(rt, K_SYMBOL, op));
  oti_push(rt, oti_name(rt, K_KEYWORD, reason));
  oti_push(rt, oti_string(rt, detail));
  return raise_with(rt, "file-error", detail, base, 4,
                    (const char*[]){":path", ":op", ":reason", ":detail"});
}

ot_value oti_ffi_error(ot_state* rt, const char* operation, const char* reason,
                       const char* message) {
  /* The strings may point into managed strings, which collection moves. */
  char* detail = oti_strndup(rt, message, strlen(message));
  char* why = detail ? oti_strndup(rt, reason, strlen(reason)) : NULL;
  size_t base = rt->sp;
  if (why) {
    oti_push(rt, oti_name(rt, K_SYMBOL, operation));
    oti_push(rt, oti_name(rt, K_SYMBOL, why));
    for (int i = 0; i < 4; i++) oti_push(rt, OT_FALSE);
    raise_with(rt, "ffi-error", detail, base, 6,
               (const char*[]){":operation", ":reason", ":library", ":symbol", ":argument",
                               ":expected-type"});
  }
  free(detail);
  free(why);
  return 0;
}
