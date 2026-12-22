#include "internal.h"

void oti_restore_params(ot_state* rt, size_t count) { rt->param_count = count; }

bool oti_bind_param(ot_state* rt, ot_value param, ot_value value) {
  if (!oti_kind(param, K_PARAM)) return oti_error(rt, "with-params requires a param");
  if (rt->param_count >= rt->stack_limit || rt->param_count >= SIZE_MAX / 2 - 1)
    return oti_error(rt, "parameter binding limit exceeded");
  if (!oti_grow(rt, (void**)&rt->params, &rt->param_capacity, 2 * (rt->param_count + 1),
                sizeof(ot_value)))
    return false;
  rt->params[2 * rt->param_count] = param;
  rt->params[2 * rt->param_count + 1] = value;
  oti_restore_params(rt, rt->param_count + 1);
  return true;
}

ot_value oti_param_call(ot_state* rt, ot_value param, size_t count) {
  if (count) {
    oti_coded_error(rt, "E0301", "params take no arguments");
    return 0;
  }
  for (size_t i = rt->param_count; i; i--)
    if (rt->params[2 * (i - 1)] == param) return rt->params[2 * (i - 1) + 1];
  return oti_as_param(param)->value;
}

/* What defparam and with-params compile to. A binding lasts until it is
 * unbound; leaving any other way, a try, cleanup or restart puts back the
 * count it recorded. */
static ot_value param_make(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%make-param", count, 2, 2)) return 0;
  ot_value param = oti_alloc(rt, K_PARAM, 2, 0);
  if (!param) return 0;
  oti_as_param(param)->name = rt->stack[first];
  oti_as_param(param)->value = rt->stack[first + 1];
  return param;
}

static ot_value param_bind(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%bind-param", count, 2, 2)) return 0;
  return oti_bind_param(rt, rt->stack[first], rt->stack[first + 1]) ? OT_NIL : 0;
}

static ot_value param_unbind(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%unbind-params", count, 1, 1)) return 0;
  ot_value n = rt->stack[first];
  if (!ot_is_int(n) || ot_to_int(n) < 0 || (size_t)ot_to_int(n) > rt->param_count)
    return oti_fail(rt, "invalid parameter stack");
  oti_restore_params(rt, rt->param_count - (size_t)ot_to_int(n));
  return OT_NIL;
}

const oti_builtin_def oti_param_builtins[] = {
    {B_MAKE_PARAM, "%make-param", param_make},
    {B_BIND_PARAM, "%bind-param", param_bind},
    {B_UNBIND_PARAMS, "%unbind-params", param_unbind},
    {0, NULL, NULL},
};
