#include "internal.h"
#include <math.h>
#include <string.h>

static const oti_builtin_def oti_core_builtins[];

static const oti_builtin_def* const builtin_modules[] = {
    oti_core_builtins,       oti_diagnostic_builtins, oti_module_builtins,    oti_bytes_builtins,
    oti_class_builtins,      oti_collection_builtins, oti_condition_builtins, oti_dev_builtins,
    oti_filesystem_builtins, oti_foreign_builtins,    oti_instance_builtins,  oti_param_builtins,
    oti_numeric_builtins,    oti_port_builtins,       oti_process_builtins,   oti_record_builtins,
    oti_reflection_builtins, oti_restart_builtins,    oti_string_builtins,    oti_support_builtins,
    oti_table_builtins,      oti_time_builtins,       oti_codegen_builtins,   oti_thread_builtins,
    oti_socket_builtins,
};

#define BUILTIN_MODULES (sizeof(builtin_modules) / sizeof(*builtin_modules))

int oti_builtin_index(const char* name) {
  for (unsigned id = 1; id < OTI_BUILTIN_LIMIT; id++) {
    const oti_builtin_def* d = oti_builtin_defs[id];
    if (d && d->name && !strcmp(name, d->name)) return (int)id;
  }
  return -1;
}

const oti_builtin_def* oti_builtin_defs[OTI_BUILTIN_LIMIT];

/* Fill oti_builtin_defs, the first time a state is created: named ids at
 * their constants, then the rest in table order. */
static bool number_builtins(ot_state* rt) {
  static bool filled;
  if (filled) return true;
  unsigned next = B_NAMED;
  for (size_t m = 0; m < BUILTIN_MODULES; m++)
    for (const oti_builtin_def* d = builtin_modules[m]; d->run; d++) {
      unsigned id = d->id ? d->id : next++;
      if (id >= OTI_BUILTIN_LIMIT || oti_builtin_defs[id])
        return oti_error(rt, "duplicate builtin, or too many");
      oti_builtin_defs[id] = d;
    }
  filled = true;
  return true;
}

ot_value oti_builtin_count_error(ot_state* rt, const oti_builtin_def* def, size_t first,
                                 size_t count) {
  /* A function that checks the count itself reports it its own way. */
  if (def->own_arity) return def->run(rt, def, first, count);
  oti_builtin_arity_error(rt, def->name ? def->name : "builtin", count, def->min,
                          def->max == ANY ? SIZE_MAX : def->max);
  return 0;
}

EXPORT_BUILTIN(oti_kind_p) { return ot_bool(oti_kind(rt->stack[first], (unsigned)self->op)); }

/* Bind each named builtin. */
bool oti_builtins(ot_state* rt) {
  if (!number_builtins(rt)) return false;
  /* otium.generic has no bindings of its own: its names resolve to core's. */
  if (oti_namespace(rt, "otium.generic", 13) == UINT32_MAX) return false;
  for (unsigned id = 1; id < OTI_BUILTIN_LIMIT; id++) {
    const char* full = oti_builtin_defs[id] ? oti_builtin_defs[id]->name : NULL;
    if (!full) continue;
    /* A name such as otium.ffi/null binds null in otium.ffi. */
    const char* slash = strncmp(full, "otium.", 6) ? NULL : strchr(full, '/');
    const char* name = slash ? slash + 1 : full;
    rt->current_namespace = slash ? oti_namespace(rt, full, (size_t)(slash - full)) : 0;
    if (rt->current_namespace == UINT32_MAX) return false;
    uint32_t global = oti_global(rt, name, strlen(name));
    if (global == UINT32_MAX) return false;
    oti_set_global(rt, global, ((ot_value)id << 8) | TAG_BUILTIN);
    rt->global_info[global].builtin = (uint16_t)(id + 1);
  }
  rt->current_namespace = 0;
  return true;
}

bool oti_number(ot_state* rt, const char* who, ot_value v, double* out) {
  if (oti_is_integer(v)) {
    *out = oti_integer_double(v);
    return true;
  }
  if (oti_kind(v, K_FLOAT)) {
    *out = oti_as_float(v)->value;
    return true;
  }
  return oti_type_error(rt, who, "a number", v);
}

/* Record E0401 unless v is a number, naming the operator. */
static bool number_operand(ot_state* rt, const oti_builtin_def* self, ot_value v) {
  if (oti_is_integer(v) || oti_kind(v, K_FLOAT)) return true;
  unsigned id = self->id;
  const char* what = id == B_DIV                                            ? "int or float"
                     : id == B_LT || id == B_LE || id == B_GT || id == B_GE ? "a real number"
                                                                            : "a number";
  return oti_type_error(rt, self->name, what, v);
}

BUILTIN(arithmetic) {
  unsigned id = self->id;
  /* While every number so far is an integer, total has the answer so far. */
  ot_value total = ot_int(id == B_MUL || id == B_DIV ? 1 : 0);
  double real = id == B_MUL || id == B_DIV ? 1 : 0;
  bool exact = !(id == B_DIV && count == 1);
  for (size_t j = 0; j < count; j++) {
    if (!number_operand(rt, self, rt->stack[first + j])) return 0;
    exact &= oti_is_integer(rt->stack[first + j]);
  }
  size_t i = 0;
  if ((id == B_SUB || id == B_DIV) && count > 1) {
    total = rt->stack[first];
    if (!exact && !oti_number(rt, self->name, total, &real)) return 0;
    i = 1;
  }
  for (; i < count; i++) {
    ot_value v = rt->stack[first + i];
    if (id == B_DIV && v == ot_int(0)) return oti_fail(rt, "division by zero");
    if (exact && id == B_DIV) {
      if (!oti_integer_divide(rt, total, v, &total, &real)) return 0;
      exact = total != OT_NIL;
    } else if (exact) {
      total = oti_integer_arithmetic(rt, id == B_ADD ? '+' : id == B_SUB ? '-' : '*', total, v);
      if (!total) return 0;
    } else {
      double operand = 0;
      if (!oti_number(rt, self->name, v, &operand)) return 0;
      switch (id) {
        case B_ADD: real += operand; break;
        case B_SUB: real -= operand; break;
        case B_MUL: real *= operand; break;
        case B_DIV: real /= operand; break;
      }
    }
  }
  return exact ? total : oti_float(rt, real);
}

BUILTIN(compare) {
  unsigned id = self->id;
  if (count < 2 && id == B_NUMEQ) {
    return count && !number_operand(rt, self, rt->stack[first]) ? 0 : OT_TRUE;
  }
  bool result = true;
  ot_value previous = OT_NIL;
  for (size_t i = 0; i < count; i++) {
    ot_value v = rt->stack[first + i];
    double current = 0;
    if (!number_operand(rt, self, v) ||
        (!oti_is_integer(v) && !oti_number(rt, self->name, v, &current)))
      return 0;
    if (i) {
      int order;
      if (oti_is_integer(previous) && oti_is_integer(v)) {
        order = oti_integer_compare(previous, v);
      } else if (oti_is_integer(previous)) order = oti_integer_real(previous, current);
      else {
        double left = 0;
        if (!oti_number(rt, self->name, previous, &left)) return 0;
        if (oti_is_integer(v)) {
          order = oti_integer_real(v, left);
          if (order != 2) order = -order;
        } else
          order = isnan(left) || isnan(current) ? 2 : left < current ? -1 : left > current ? 1 : 0;
      }
      switch (id) {
        case B_LT: result &= order == -1; break;
        case B_LE: result &= order == -1 || order == 0; break;
        case B_GT: result &= order == 1; break;
        case B_GE: result &= order == 1 || order == 0; break;
        case B_NUMEQ: result &= order == 0; break;
      }
    }
    previous = v;
  }
  return ot_bool(result);
}

/* Quasiquote copies only the splice prefix; its final tail can be any value. */
BUILTIN(quasi_append) {
  size_t length = oti_list_length(rt->stack[first]);
  if (length == OTI_CYCLIC) return oti_fail(rt, "cyclic quasiquote splice");
  if (length == OTI_IMPROPER) return oti_fail(rt, "quasiquote splice needs a proper list");
  ot_value slots[] = {rt->stack[first], rt->stack[first + 1], OT_EMPTY, OT_EMPTY};
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, slots, 4);
  while (slots[0] != OT_EMPTY) {
    ot_value pair = oti_alloc(rt, K_PAIR, 2, 0);
    if (!pair) {
      slots[2] = 0;
      break;
    }
    oti_as_pair(pair)->car = oti_car(slots[0]);
    oti_as_pair(pair)->cdr = slots[1];
    if (slots[2] == OT_EMPTY) slots[2] = pair;
    else oti_as_pair(slots[3])->cdr = pair;
    slots[3] = pair;
    slots[0] = oti_cdr(slots[0]);
  }
  ot_value result = slots[2] == OT_EMPTY ? slots[1] : slots[2];
  oti_roots_pop(&rt->heap, &roots);
  return result;
}

BUILTIN(eval_in_namespace) {
  uint32_t saved = rt->current_namespace;
  rt->current_namespace = (uint32_t)ot_to_int(rt->stack[first]);
  ot_value result = oti_eval_value(rt, rt->stack[first + 1]);
  rt->current_namespace = saved;
  return result;
}

BUILTIN(exit_builtin) {
  if (count > 1 || (count && (!ot_is_int(rt->stack[first]) || ot_to_int(rt->stack[first]) < 0 ||
                              ot_to_int(rt->stack[first]) > 255))) {
    return oti_fail(rt, "exit status must be an integer from 0 to 255");
  }
  rt->exit_status = count ? (int)ot_to_int(rt->stack[first]) : 0;
  rt->exit_pending = true;
  return oti_fail(rt, "exit requested");
}

ot_value oti_list_from(ot_state* rt, size_t first, size_t count) {
  ot_value result = OT_EMPTY;
  oti_roots root;
  oti_roots_push(&rt->heap, &root, &result, 1);
  for (size_t i = count; i > 0; i--) {
    ot_value pair = oti_alloc(rt, K_PAIR, 2, 0);
    if (!pair) {
      result = 0;
      break;
    }
    oti_as_pair(pair)->car = rt->stack[first + i - 1];
    oti_as_pair(pair)->cdr = result;
    result = pair;
  }
  oti_roots_pop(&rt->heap, &root);
  return result;
}

/* remainder and modulo differ only in the sign of a nonzero result. */
BUILTIN(remainder_modulo) {
  bool modulo = self->id == B_MODULO;
  ot_value a = rt->stack[first], b = rt->stack[first + 1];
  if (!oti_is_integer(a)) return oti_fail_type(rt, self->name, "an integer", a);
  if (!oti_is_integer(b)) return oti_fail_type(rt, self->name, "an integer", b);
  if (b == ot_int(0)) return oti_fail(rt, "division by zero");
  ot_value r = oti_integer_arithmetic(rt, '%', a, b);
  b = rt->stack[first + 1];
  if (!r || !modulo || r == ot_int(0)) return r;
  bool negative = oti_integer_compare(r, ot_int(0)) < 0;
  if (negative == (oti_integer_compare(b, ot_int(0)) < 0)) return r;
  return oti_integer_arithmetic(rt, '+', r, b);
}

BUILTIN(eq_builtin) { return ot_bool(rt->stack[first] == rt->stack[first + 1]); }

BUILTIN(not_builtin) { return ot_bool(!oti_truth(rt->stack[first])); }

BUILTIN(null_builtin) { return ot_bool(rt->stack[first] == OT_EMPTY); }

BUILTIN(nil_builtin) { return ot_bool(rt->stack[first] == OT_NIL); }

BUILTIN(integer_builtin) {
  ot_value a = rt->stack[first];
  double real;
  if (oti_is_integer(a)) return OT_TRUE;
  if (!oti_kind(a, K_FLOAT)) return OT_FALSE;
  real = oti_as_float(a)->value;
  return ot_bool(isfinite(real) && trunc(real) == real);
}

BUILTIN(number_builtin) {
  ot_value a = rt->stack[first];
  return ot_bool(oti_is_integer(a) || oti_kind(a, K_FLOAT));
}

BUILTIN(cons_builtin) {
  ot_value pair = oti_alloc(rt, K_PAIR, 2, 0);
  if (pair) {
    oti_as_pair(pair)->car = rt->stack[first];
    oti_as_pair(pair)->cdr = rt->stack[first + 1];
  }
  return pair;
}

static bool pair_argument(ot_state* rt, const char* who, ot_value a) {
  return oti_kind(a, K_PAIR) || oti_type_error(rt, who, "a pair", a);
}

BUILTIN(car_builtin) {
  if (!pair_argument(rt, "car", rt->stack[first])) return 0;
  return oti_car(rt->stack[first]);
}

BUILTIN(cdr_builtin) {
  if (!pair_argument(rt, "cdr", rt->stack[first])) return 0;
  return oti_cdr(rt->stack[first]);
}

/* Pairs inside table keys are frozen so the key's hash cannot change. */
/* Both mutators are named set-pair! in their errors. */
static bool mutable_pair(ot_state* rt, ot_value a) {
  if (!oti_kind(a, K_PAIR)) return oti_type_error(rt, "set-pair!", "pair", a);
  if (!object_frozen(a)) return true;
  return oti_error(rt, "frozen table key");
}

BUILTIN(set_car_builtin) {
  if (!mutable_pair(rt, rt->stack[first])) return 0;
  ot_value a = rt->stack[first];
  oti_as_pair(a)->car = rt->stack[first + 1];
  return a;
}

BUILTIN(set_cdr_builtin) {
  if (!mutable_pair(rt, rt->stack[first])) return 0;
  ot_value a = rt->stack[first];
  oti_as_pair(a)->cdr = rt->stack[first + 1];
  return a;
}

BUILTIN(list_builtin) { return oti_list_from(rt, first, count); }

static const oti_builtin_def oti_core_builtins[] = {
    {"+", 0, ANY, arithmetic, .id = B_ADD},
    {"-", 1, ANY, arithmetic, .id = B_SUB},
    {"*", 0, ANY, arithmetic, .id = B_MUL},
    {"/", 1, ANY, arithmetic, .id = B_DIV},
    {"<", 2, ANY, compare, .id = B_LT},
    {"<=", 2, ANY, compare, .id = B_LE},
    {">", 2, ANY, compare, .id = B_GT},
    {">=", 2, ANY, compare, .id = B_GE},
    {"=", 0, ANY, compare, .id = B_NUMEQ},
    {"remainder", 2, 2, remainder_modulo},
    {"modulo", 2, 2, remainder_modulo, .id = B_MODULO},
    {"eq?", 2, 2, eq_builtin, .id = B_EQ},
    {"not", 1, 1, not_builtin, .id = B_NOT},
    {"cons", 2, 2, cons_builtin, .id = B_CONS},
    {"car", 1, 1, car_builtin, .id = B_CAR},
    {"cdr", 1, 1, cdr_builtin, .id = B_CDR},
    {"list", 0, ANY, list_builtin},
    {"null?", 1, 1, null_builtin, .id = B_NULL},
    {"nil?", 1, 1, nil_builtin},
    {"pair?", 1, 1, oti_kind_p, .op = K_PAIR, .id = B_PAIR},
    {"integer?", 1, 1, integer_builtin},
    {"number?", 1, 1, number_builtin},
    {"set-car!", 2, 2, set_car_builtin},
    {"set-cdr!", 2, 2, set_cdr_builtin},
    {"error", 1, ANY, oti_raise},
    {"signal", 1, ANY, oti_signal},
    {"exit", 0, ANY, exit_builtin},
    {"otium.reader/tokens", 1, 1, oti_tokens},
    {"%qq-append", 2, 2, quasi_append},
    {NULL, 2, 2, eval_in_namespace, .id = B_EVAL_IN_NAMESPACE},
    {0},
};
