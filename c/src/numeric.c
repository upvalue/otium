#include "internal.h"
#include <limits.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

static ot_value wrapped(uintptr_t bits) { return (bits << 1) | 1; }

static ot_value integral(ot_state* rt, double n) {
  if (!isfinite(n) || n < (double)(INTPTR_MIN / 2) || n >= -(double)(INTPTR_MIN / 2))
    return oti_fail(rt, "integer conversion out of range");
  return ot_int((intptr_t)n);
}

static bool numeric_integers(ot_state* rt, const char* who, size_t first, size_t count) {
  for (size_t i = 0; i < count; i++)
    if (!ot_is_int(rt->stack[first + i]))
      return oti_type_error(rt, who, "an integer", rt->stack[first + i]);
  return true;
}

/* bitwise-and, bitwise-ior and bitwise-xor fold any number of integers. */
BUILTIN(numeric_bit_fold) {
  if (!numeric_integers(rt, self->name, first, count)) return 0;
  uintptr_t bits = self->op == '&' ? UINTPTR_MAX : 0;
  for (size_t i = 0; i < count; i++) {
    uintptr_t n = (uintptr_t)ot_to_int(rt->stack[first + i]);
    if (self->op == '&') bits &= n;
    else if (self->op == '|') bits |= n;
    else bits ^= n;
  }
  return wrapped(bits);
}

BUILTIN(numeric_bit_not) {
  if (!numeric_integers(rt, "bitwise-not", first, count)) return 0;
  return wrapped(~(uintptr_t)ot_to_int(rt->stack[first]));
}

BUILTIN(numeric_bit_shift) {
  if (!numeric_integers(rt, "bitwise-arithmetic-shift", first, count)) return 0;
  intptr_t n = ot_to_int(rt->stack[first]), shift = ot_to_int(rt->stack[first + 1]);
  const intptr_t width = sizeof(ot_value) * CHAR_BIT - 1;
  if (!n) return ot_int(0);
  if (shift <= -width) return ot_int(n < 0 ? -1 : 0);
  if (shift < 0) {
    unsigned right = (unsigned)-shift;
    uintptr_t magnitude = n < 0 ? ~(uintptr_t)n : (uintptr_t)n;
    magnitude >>= right;
    return wrapped(n < 0 ? ~magnitude : magnitude);
  }
  if (shift >= width) return oti_fail(rt, "integer shift overflow");
  uintptr_t magnitude = n < 0 ? 0 - (uintptr_t)n : (uintptr_t)n;
  uintptr_t limit = n < 0 ? (uintptr_t)INTPTR_MAX / 2 + 1 : (uintptr_t)INTPTR_MAX / 2;
  if (magnitude > (limit >> shift)) return oti_fail(rt, "integer shift overflow");
  return wrapped((uintptr_t)n << shift);
}

/* min and max. self->op is the order that makes a later argument the better one. */
BUILTIN(numeric_extremum) {
  const char* who = self->name;
  ot_value selected = rt->stack[first];
  double best;
  if (!oti_number(rt, who, selected, &best)) return 0;
  bool inexact = !ot_is_int(selected);
  for (size_t i = 1; i < count; i++) {
    ot_value v = rt->stack[first + i];
    double n;
    if (!oti_number(rt, who, v, &n)) return 0;
    inexact |= !ot_is_int(v);
    int order;
    if (ot_is_int(selected) && ot_is_int(v)) {
      intptr_t a = ot_to_int(selected), b = ot_to_int(v);
      order = a < b ? -1 : a > b ? 1 : 0;
    } else if (ot_is_int(selected)) order = oti_integer_real(ot_to_int(selected), n);
    else if (ot_is_int(v)) {
      order = oti_integer_real(ot_to_int(v), best);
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
  if (!ot_is_int(n)) return oti_fail_type(rt, "quotient", "an integer", n);
  if (!ot_is_int(d)) return oti_fail_type(rt, "quotient", "an integer", d);
  if (!ot_to_int(d)) return oti_fail(rt, "division by zero");
  return wrapped((uintptr_t)(ot_to_int(n) / ot_to_int(d)));
}

BUILTIN(numeric_abs) {
  double a;
  if (!numeric_args(rt, self, first, count, &a, NULL)) return 0;
  ot_value value = rt->stack[first];
  if (ot_is_int(value)) {
    intptr_t n = ot_to_int(value);
    return wrapped(n < 0 ? 0 - (uintptr_t)n : (uintptr_t)n);
  }
  return oti_float(rt, fabs(a));
}

enum { IS_EXACT, IS_INEXACT, IS_FINITE, IS_INFINITE, IS_NAN };

/* exact?, inexact?, finite?, infinite? and nan?. */
BUILTIN(numeric_classify) {
  double a;
  if (!numeric_args(rt, self, first, count, &a, NULL)) return 0;
  switch (self->op) {
    case IS_EXACT: return ot_bool(ot_is_int(rt->stack[first]));
    case IS_INEXACT: return ot_bool(!ot_is_int(rt->stack[first]));
    case IS_FINITE: return ot_bool(isfinite(a));
    case IS_INFINITE: return ot_bool(isinf(a));
    default: return ot_bool(isnan(a));
  }
}

BUILTIN(numeric_exact) {
  double a;
  if (!numeric_args(rt, self, first, count, &a, NULL)) return 0;
  ot_value value = rt->stack[first];
  if (ot_is_int(value)) return value;
  if (trunc(a) != a) return oti_fail_type(rt, "exact", "an integer-valued number", value);
  return integral(rt, a);
}

BUILTIN(numeric_inexact) {
  double a;
  if (!numeric_args(rt, self, first, count, &a, NULL)) return 0;
  ot_value value = rt->stack[first];
  return ot_is_int(value) ? oti_float(rt, a) : value;
}

/* floor, ceiling, round and truncate. */
BUILTIN(numeric_rounding) {
  double a;
  if (!numeric_args(rt, self, first, count, &a, NULL)) return 0;
  return ot_is_int(rt->stack[first]) ? rt->stack[first] : integral(rt, self->math(a));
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
  if (ot_is_int(value) && ot_is_int(power) && ot_to_int(power) >= 0) {
    uintptr_t base = (uintptr_t)ot_to_int(value), exponent = (uintptr_t)ot_to_int(power),
              result = 1;
    while (exponent) {
      if (exponent & 1) result *= base;
      exponent >>= 1;
      base *= base;
    }
    return wrapped(result);
  }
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
