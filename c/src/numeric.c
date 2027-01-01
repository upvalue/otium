#include "internal.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

static bool numeric_integers(ot_state* rt, const char* who, size_t first, size_t count) {
  for (size_t i = 0; i < count; i++)
    if (!oti_is_integer(rt->stack[first + i]))
      return oti_type_error(rt, who, "an integer", rt->stack[first + i]);
  return true;
}

/* bitwise-and, bitwise-ior and bitwise-xor fold any number of integers. */
BUILTIN(numeric_bit_fold) {
  if (!numeric_integers(rt, self->name, first, count)) return 0;
  ot_value bits = ot_int(self->op == '&' ? -1 : 0);
  for (size_t i = 0; bits && i < count; i++)
    bits = oti_integer_arithmetic(rt, (char)self->op, bits, rt->stack[first + i]);
  return bits;
}

BUILTIN(numeric_bit_not) {
  if (!numeric_integers(rt, "bitwise-not", first, count)) return 0;
  return oti_integer_arithmetic(rt, '^', rt->stack[first], ot_int(-1));
}

BUILTIN(numeric_bit_shift) {
  if (!numeric_integers(rt, "bitwise-arithmetic-shift", first, count)) return 0;
  return oti_integer_shift(rt, rt->stack[first], oti_integer_value(rt->stack[first + 1]));
}

/* min and max. self->op is the order that makes a later argument the better one. */
BUILTIN(numeric_extremum) {
  const char* who = self->name;
  ot_value selected = rt->stack[first];
  double best;
  if (!oti_number(rt, who, selected, &best)) return 0;
  bool inexact = !oti_is_integer(selected);
  for (size_t i = 1; i < count; i++) {
    ot_value v = rt->stack[first + i];
    double n;
    if (!oti_number(rt, who, v, &n)) return 0;
    inexact |= !oti_is_integer(v);
    int order;
    if (oti_is_integer(selected) && oti_is_integer(v)) order = oti_integer_compare(selected, v);
    else if (oti_is_integer(selected)) order = oti_integer_real(selected, n);
    else if (oti_is_integer(v)) {
      order = oti_integer_real(v, best);
      if (order != 2) order = -order;
    } else order = best < n ? -1 : best > n ? 1 : 0;
    if (isnan(n) || (!isnan(best) && order == self->op)) {
      selected = v;
      best = n;
    }
  }
  return inexact ? oti_float(rt, best) : selected;
}

/* The arguments, one or two, as doubles. */
static bool numeric_args(ot_state* rt, const oti_builtin_def* self, size_t first, size_t count,
                         double* a, double* b) {
  if (!oti_number(rt, self->name, rt->stack[first], a)) return false;
  return count != 2 || oti_number(rt, self->name, rt->stack[first + 1], b);
}

BUILTIN(numeric_quotient) {
  double a, b;
  if (!numeric_args(rt, self, first, count, &a, &b)) return 0;
  ot_value n = rt->stack[first], d = rt->stack[first + 1];
  if (!oti_is_integer(n)) return oti_fail_type(rt, "quotient", "an integer", n);
  if (!oti_is_integer(d)) return oti_fail_type(rt, "quotient", "an integer", d);
  if (d == ot_int(0)) return oti_fail(rt, "division by zero");
  return oti_integer_arithmetic(rt, '/', n, d);
}

BUILTIN(numeric_abs) {
  double a;
  if (!numeric_args(rt, self, first, count, &a, NULL)) return 0;
  ot_value value = rt->stack[first];
  if (oti_is_integer(value))
    return oti_integer_value(value) < 0 ? oti_integer_arithmetic(rt, '-', ot_int(0), value) : value;
  return oti_float(rt, fabs(a));
}

enum { IS_EXACT, IS_INEXACT, IS_FINITE, IS_INFINITE, IS_NAN };

/* exact?, inexact?, finite?, infinite? and nan?. */
BUILTIN(numeric_classify) {
  double a;
  if (!numeric_args(rt, self, first, count, &a, NULL)) return 0;
  switch (self->op) {
    case IS_EXACT: return ot_bool(oti_is_integer(rt->stack[first]));
    case IS_INEXACT: return ot_bool(!oti_is_integer(rt->stack[first]));
    case IS_FINITE: return ot_bool(isfinite(a));
    case IS_INFINITE: return ot_bool(isinf(a));
    default: return ot_bool(isnan(a));
  }
}

BUILTIN(numeric_exact) {
  double a;
  if (!numeric_args(rt, self, first, count, &a, NULL)) return 0;
  ot_value value = rt->stack[first];
  if (oti_is_integer(value)) return value;
  if (trunc(a) != a) return oti_fail_type(rt, "exact", "an integer-valued number", value);
  return oti_integer_from_real(rt, a);
}

BUILTIN(numeric_inexact) {
  double a;
  if (!numeric_args(rt, self, first, count, &a, NULL)) return 0;
  ot_value value = rt->stack[first];
  return oti_is_integer(value) ? oti_float(rt, a) : value;
}

/* floor, ceiling, round and truncate. */
BUILTIN(numeric_rounding) {
  double a;
  if (!numeric_args(rt, self, first, count, &a, NULL)) return 0;
  return oti_is_integer(rt->stack[first]) ? rt->stack[first]
                                          : oti_integer_from_real(rt, self->math(a));
}

/* The functions of one argument from libm. */
BUILTIN(numeric_libm) {
  double a;
  if (!numeric_args(rt, self, first, count, &a, NULL)) return 0;
  return oti_float(rt, self->math(a));
}

BUILTIN(numeric_atan) {
  double a, b = 0;
  if (!numeric_args(rt, self, first, count, &a, &b)) return 0;
  return oti_float(rt, count == 2 ? atan2(a, b) : atan(a));
}

BUILTIN(numeric_expt) {
  double a, b;
  if (!numeric_args(rt, self, first, count, &a, &b)) return 0;
  ot_value value = rt->stack[first], power = rt->stack[first + 1];
  if (oti_is_integer(value) && oti_is_integer(power) && oti_integer_value(power) >= 0)
    return oti_integer_power(rt, value, power);
  return oti_float(rt, pow(a, b));
}

const oti_builtin_def oti_numeric_builtins[] = {
    {"quotient", 2, 2, numeric_quotient},
    {"abs", 1, 1, numeric_abs},
    {"min", 1, ANY, numeric_extremum, .op = 1},
    {"max", 1, ANY, numeric_extremum, .op = -1},
    {"floor", 1, 1, numeric_rounding, .math = floor},
    {"ceiling", 1, 1, numeric_rounding, .math = ceil},
    {"round", 1, 1, numeric_rounding, .math = round},
    {"truncate", 1, 1, numeric_rounding, .math = trunc},
    {"sqrt", 1, 1, numeric_libm, .math = sqrt},
    {"exp", 1, 1, numeric_libm, .math = exp},
    {"log", 1, 1, numeric_libm, .math = log},
    {"sin", 1, 1, numeric_libm, .math = sin},
    {"cos", 1, 1, numeric_libm, .math = cos},
    {"tan", 1, 1, numeric_libm, .math = tan},
    {"asin", 1, 1, numeric_libm, .math = asin},
    {"acos", 1, 1, numeric_libm, .math = acos},
    {"atan", 1, 2, numeric_atan},
    {"expt", 2, 2, numeric_expt},
    {"exact", 1, 1, numeric_exact},
    {"inexact", 1, 1, numeric_inexact},
    {"exact?", 1, 1, numeric_classify, .op = IS_EXACT},
    {"inexact?", 1, 1, numeric_classify, .op = IS_INEXACT},
    {"nan?", 1, 1, numeric_classify, .op = IS_NAN},
    {"infinite?", 1, 1, numeric_classify, .op = IS_INFINITE},
    {"finite?", 1, 1, numeric_classify, .op = IS_FINITE},
    {"bitwise-and", 0, ANY, numeric_bit_fold, .op = '&'},
    {"bitwise-ior", 0, ANY, numeric_bit_fold, .op = '|'},
    {"bitwise-xor", 0, ANY, numeric_bit_fold, .op = '^'},
    {"bitwise-not", 1, 1, numeric_bit_not},
    {"bitwise-arithmetic-shift", 2, 2, numeric_bit_shift},
    {0},
};

/* Find the least significant-digit precision that round-trips, then use the
 * same fixed/exponent thresholds as the primary runtime. */
size_t oti_format_float(double value, char* buffer, size_t size) {
  if (isnan(value)) return (size_t)snprintf(buffer, size, "+nan.0");
  if (isinf(value)) return (size_t)snprintf(buffer, size, "%cinf.0", signbit(value) ? '-' : '+');
  if (value == 0) return (size_t)snprintf(buffer, size, "%s0.0", signbit(value) ? "-" : "");
  char scientific[40];
  for (int precision = 0; precision <= 16; precision++) {
    snprintf(scientific, sizeof(scientific), "%.*e", precision, value);
    double parsed = strtod(scientific, NULL);
    if (!memcmp(&value, &parsed, sizeof(value))) break;
  }
  char* exponent_text = strchr(scientific, 'e');
  int exponent = (int)strtol(exponent_text + 1, NULL, 10);
  *exponent_text = 0;
  if (exponent < -3 || exponent >= 10)
    return (size_t)snprintf(buffer, size, "%se%d", scientific, exponent);
  char digits[18];
  size_t count = 0;
  for (char* p = scientific + (scientific[0] == '-'); *p; p++)
    if (*p != '.') digits[count++] = *p;
  char fixed[64], *out = fixed;
  if (scientific[0] == '-') *out++ = '-';
  int point = exponent + 1;
  if (point <= 0) {
    *out++ = '0';
    *out++ = '.';
    for (int i = 0; i < -point; i++) *out++ = '0';
    memcpy(out, digits, count);
    out += count;
  } else {
    for (int i = 0; i < point; i++) *out++ = (size_t)i < count ? digits[i] : '0';
    *out++ = '.';
    if ((size_t)point >= count) *out++ = '0';
    else {
      memcpy(out, digits + point, count - (size_t)point);
      out += count - (size_t)point;
    }
  }
  *out = 0;
  return (size_t)snprintf(buffer, size, "%s", fixed);
}
