#include "internal.h"
#include <inttypes.h>
#include <math.h>
#include <string.h>

/* Integers of any size.
 *
 * One that fits in a tagged word is always that word. Any other is a K_INTEGER
 * object, which holds its digits: 32 bits each on every target, low ones
 * first, in two's complement and with no more of them than it takes. So equal
 * integers have the same digits.
 *
 * An operation allocates its result at the largest size it could have, and
 * its working space before that, then looks up where its operands are now and
 * computes. Nothing allocates while there are pointers to digits. */

typedef uint32_t digit;
typedef uint64_t two_digits;

enum { DIGIT_BITS = 32 };

/* A million bits. Past this an operation fails, rather than run for minutes
 * where nothing can interrupt it. */
#define MAX_DIGITS ((size_t)1 << 15)

/* --- Digit arrays --------------------------------------------------------- */

/* The functions in this section are from QuickJS, by Fabrice Bellard and
 * Charlie Gordon, and are used under its MIT license; see COPYING.md. */

static digit digits_add(digit* to, const digit* a, const digit* b, size_t n) {
  digit carry = 0;
  for (size_t i = 0; i < n; i++) {
    two_digits t = (two_digits)a[i] + b[i] + carry;
    to[i] = (digit)t;
    carry = (digit)(t >> DIGIT_BITS);
  }
  return carry;
}

static digit digits_subtract(digit* to, const digit* a, const digit* b, size_t n) {
  digit borrow = 0;
  for (size_t i = 0; i < n; i++) {
    two_digits t = (two_digits)a[i] - b[i] - borrow;
    to[i] = (digit)t;
    borrow = (digit)(t >> DIGIT_BITS) & 1;
  }
  return borrow;
}

/* to = 0 - a */
static void digits_negate(digit* to, const digit* a, size_t n) {
  digit carry = 1;
  for (size_t i = 0; i < n; i++) {
    digit v = ~a[i] + carry;
    carry = v < carry;
    to[i] = v;
  }
}

/* to = a * b + carry. Returns the digit above. */
static digit digits_multiply_1(digit* to, const digit* a, size_t n, digit b, digit carry) {
  for (size_t i = 0; i < n; i++) {
    two_digits t = (two_digits)a[i] * b + carry;
    to[i] = (digit)t;
    carry = (digit)(t >> DIGIT_BITS);
  }
  return carry;
}

/* to += a * b. Returns the digit above. */
static digit digits_add_product(digit* to, const digit* a, size_t n, digit b) {
  digit carry = 0;
  for (size_t i = 0; i < n; i++) {
    two_digits t = (two_digits)a[i] * b + carry + to[i];
    to[i] = (digit)t;
    carry = (digit)(t >> DIGIT_BITS);
  }
  return carry;
}

/* to -= a * b. Returns what to take from the digit above. */
static digit digits_subtract_product(digit* to, const digit* a, size_t n, digit b) {
  digit borrow = 0;
  for (size_t i = 0; i < n; i++) {
    two_digits t = to[i] - (two_digits)a[i] * b - borrow;
    to[i] = (digit)t;
    borrow = 0 - (digit)(t >> DIGIT_BITS);
  }
  return borrow;
}

/* to = a / b, and returns the remainder. */
static digit digits_divide_1(digit* to, const digit* a, size_t n, digit b) {
  digit rest = 0;
  for (size_t i = n; i-- > 0;) {
    two_digits t = (two_digits)rest << DIGIT_BITS | a[i];
    to[i] = (digit)(t / b);
    rest = (digit)(t % b);
  }
  return rest;
}

/* to has an + bn digits. */
static void digits_multiply(digit* to, const digit* a, size_t an, const digit* b, size_t bn) {
  to[an] = digits_multiply_1(to, a, an, b[0], 0);
  for (size_t i = 1; i < bn; i++) to[i + an] = digits_add_product(to + i, a, an, b[i]);
}

/* Divides a by b, whose top bit is set. an is at least bn. The quotient has
 * an - bn + 1 digits, and the remainder is left in the low bn digits of a. */
static void digits_divide(digit* quotient, digit* a, size_t an, const digit* b, size_t bn) {
  if (bn == 1) {
    a[0] = digits_divide_1(quotient, a, an, b[0]);
    return;
  }
  digit top = b[bn - 1];
  size_t n = an - bn;
  /* The first digit of the quotient is 0 or 1. */
  digit q = 1;
  for (size_t j = bn; j-- > 0;)
    if (a[n + j] != b[j]) {
      q = a[n + j] > b[j];
      break;
    }
  quotient[n] = q;
  if (q) digits_subtract(a + n, a + n, b, bn);
  for (size_t i = n; i-- > 0;) {
    /* Guess the digit from the top ones. The guess is never too small. */
    if (a[i + bn] >= top) q = UINT32_MAX;
    else q = (digit)(((two_digits)a[i + bn] << DIGIT_BITS | a[i + bn - 1]) / top);
    digit above = a[i + bn], borrow = digits_subtract_product(a + i, b, bn, q);
    a[i + bn] = above - borrow;
    if (above < borrow) do
        q--;
      while (!digits_add(a + i, a + i, b, bn) || ++a[i + bn]);
    quotient[i] = q;
  }
}

/* shift is from 1 to 31. Returns the bits shifted out. */
static digit digits_shift_left(digit* to, const digit* a, size_t n, unsigned shift) {
  digit low = 0;
  for (size_t i = 0; i < n; i++) {
    digit v = a[i];
    to[i] = v << shift | low;
    low = v >> (DIGIT_BITS - shift);
  }
  return low;
}

/* The same, to the right, with the bits of high coming in at the top. */
static void digits_shift_right(digit* to, const digit* a, size_t n, unsigned shift, digit high) {
  for (size_t i = n; i-- > 0;) {
    digit v = a[i];
    to[i] = v >> shift | high << (DIGIT_BITS - shift);
    high = v;
  }
}

/* --- Integers as digits --------------------------------------------------- */

static oti_integer_obj* big(ot_value v) { return OTI_CAST(oti_integer_obj, K_INTEGER, v); }

/* The digits of an integer. They move with the object, so a view is good
 * until the next allocation. */
typedef struct {
  const digit* digits;
  size_t count;
  digit word[2];
} view;

static size_t normal_count(const digit* digits, size_t n) {
  while (n > 1 && digits[n - 1] == (digits[n - 2] >> (DIGIT_BITS - 1) ? UINT32_MAX : 0)) n--;
  return n;
}

static void look(view* w, ot_value v) {
  if (ot_is_int(v)) {
    uint64_t n = (uint64_t)(int64_t)ot_to_int(v);
    w->word[0] = (digit)n;
    w->word[1] = (digit)(n >> DIGIT_BITS);
    w->digits = w->word;
    w->count = normal_count(w->word, 2);
  } else {
    w->digits = big(v)->digits;
    w->count = big(v)->count;
  }
}

/* The digit that goes on forever above the ones a view has. */
static digit extension(const view* w) {
  return w->digits[w->count - 1] >> (DIGIT_BITS - 1) ? UINT32_MAX : 0;
}

static digit digit_at(const view* w, size_t i) {
  return i < w->count ? w->digits[i] : extension(w);
}

static ot_value big_new(ot_state* rt, size_t count) {
  if (count > MAX_DIGITS) return oti_fail(rt, "integer too large");
  ot_value v = oti_alloc(rt, K_INTEGER, 0, sizeof(uint32_t) + count * sizeof(digit));
  if (v) big(v)->count = (uint32_t)count;
  return v;
}

/* A new object as the integer its digits make: with the spare ones dropped,
 * or as a tagged word when that will do. */
static ot_value big_finish(ot_value v) {
  const digit* digits = big(v)->digits;
  size_t n = normal_count(digits, big(v)->count);
  if (n <= 2) {
    int64_t word = n == 1 ? (int64_t)(int32_t)digits[0]
                          : (int64_t)((uint64_t)digits[1] << DIGIT_BITS | digits[0]);
    if (word >= OTI_IMMEDIATE_MIN && word <= OTI_IMMEDIATE_MAX) return ot_int((intptr_t)word);
  }
  big(v)->count = (uint32_t)n;
  return v;
}

/* --- Conversions ---------------------------------------------------------- */

static ot_value from_digits(ot_state* rt, const digit* digits, size_t count) {
  ot_value v = big_new(rt, count);
  if (!v) return 0;
  memcpy(big(v)->digits, digits, count * sizeof(digit));
  return big_finish(v);
}

ot_value oti_big_integer(ot_state* rt, int64_t n) {
  digit digits[] = {(digit)(uint64_t)n, (digit)((uint64_t)n >> DIGIT_BITS)};
  return from_digits(rt, digits, 2);
}

ot_value oti_integer_unsigned(ot_state* rt, uint64_t n) {
  digit digits[] = {(digit)n, (digit)(n >> DIGIT_BITS), 0};
  return n <= INT64_MAX ? oti_integer(rt, (int64_t)n) : from_digits(rt, digits, 3);
}

bool oti_big_integer_value(ot_value v, int64_t* out) {
  const oti_integer_obj* o = big(v);
  if (o->count > 2) {
    *out = o->digits[o->count - 1] >> (DIGIT_BITS - 1) ? INT64_MIN : INT64_MAX;
    return false;
  }
  *out = o->count == 1 ? (int64_t)(int32_t)o->digits[0]
                       : (int64_t)((uint64_t)o->digits[1] << DIGIT_BITS | o->digits[0]);
  return true;
}

bool oti_integer_uint64(ot_value v, uint64_t* out) {
  int64_t n;
  if (oti_integer_int64(v, &n)) {
    *out = (uint64_t)n;
    return n >= 0;
  }
  const oti_integer_obj* o = big(v);
  *out = (uint64_t)o->digits[1] << DIGIT_BITS | o->digits[0];
  return o->count == 3 && !o->digits[2];
}

/* Digit i of the magnitude, when the lowest digit that isn't zero is low. */
static digit magnitude_digit(const view* w, size_t low, size_t i) {
  if (!extension(w) || i < low) return w->digits[i];
  return i == low ? 0 - w->digits[i] : ~w->digits[i];
}

/* A number as a fraction, from a half to one in size, and a power of two. */
static double fraction(const view* w, int* exponent) {
  size_t low = 0, top = w->count - 1;
  *exponent = 0;
  while (low < w->count && !w->digits[low]) low++;
  if (low == w->count) return 0;
  while (!magnitude_digit(w, low, top)) top--;
  digit first = magnitude_digit(w, low, top);
  digit second = top ? magnitude_digit(w, low, top - 1) : 0;
  digit third = top > 1 ? magnitude_digit(w, low, top - 2) : 0;
  /* The top 64 bits, with the last set if any below them are, round to a
   * double as the whole number would. */
  unsigned shift = (unsigned)__builtin_clz(first);
  two_digits bits = ((two_digits)first << DIGIT_BITS | second) << shift;
  if (shift) bits |= third >> (DIGIT_BITS - shift);
  if ((digit)(third << shift) || (top > 2 && low < top - 2)) bits |= 1;
  double n = frexp((double)bits, exponent);
  *exponent += (int)(top + 1) * DIGIT_BITS - (int)shift - 64;
  return extension(w) ? -n : n;
}

double oti_integer_double(ot_value v) {
  int64_t n;
  if (oti_integer_int64(v, &n)) return (double)n;
  view w;
  int exponent;
  look(&w, v);
  double f = fraction(&w, &exponent);
  return ldexp(f, exponent);
}

/* The most digits a double has, with one for the sign. */
#define REAL_DIGITS 35

/* The digits of a finite double with no fraction. */
static size_t real_digits(double real, digit digits[REAL_DIGITS]) {
  int exponent;
  uint64_t bits = (uint64_t)ldexp(frexp(fabs(real), &exponent), 53);
  exponent -= 53;
  if (exponent < 0) {
    bits = exponent > -64 ? bits >> -exponent : 0;
    exponent = 0;
  }
  memset(digits, 0, REAL_DIGITS * sizeof(digit));
  size_t at = (size_t)exponent / DIGIT_BITS;
  unsigned shift = (unsigned)exponent % DIGIT_BITS;
  digit parts[] = {(digit)bits, (digit)(bits >> DIGIT_BITS)};
  if (shift) digits[at + 2] = digits_shift_left(digits + at, parts, 2, shift);
  else memcpy(digits + at, parts, sizeof(parts));
  if (real < 0) digits_negate(digits, digits, at + 4);
  return normal_count(digits, at + 4);
}

ot_value oti_integer_from_real(ot_state* rt, double real) {
  digit digits[REAL_DIGITS];
  if (!isfinite(real)) return oti_fail(rt, "integer conversion out of range");
  size_t count = real_digits(real, digits);
  return from_digits(rt, digits, count);
}

ot_value oti_integer_from_text(ot_state* rt, const char* text, size_t length, unsigned base) {
  bool negative = length && *text == '-';
  if (length && (*text == '-' || *text == '+')) {
    text++;
    length--;
  }
  if (base == 16 && length > 1) {
    text += 2;
    length -= 2;
  }
  while (length > 1 && *text == '0') {
    text++;
    length--;
  }
  /* Four bits for each character is enough for either base. */
  ot_value v = big_new(rt, length / 8 + 2);
  if (!v) return 0;
  digit* digits = big(v)->digits;
  size_t count = 0;
  for (size_t i = 0; i < length;) {
    /* As many characters at a time as fit in a digit. */
    digit scale = 1, part = 0;
    for (unsigned k = 0; k < (base == 16 ? 7 : 9) && i < length; k++, i++) {
      char c = text[i];
      scale *= base;
      part = part * base + (digit)(c <= '9' ? c - '0' : (c | 32) - 'a' + 10);
    }
    digit carry = digits_multiply_1(digits, digits, count, scale, part);
    if (carry) digits[count++] = carry;
  }
  size_t size = big(v)->count;
  while (count < size) digits[count++] = 0;
  if (negative) digits_negate(digits, digits, size);
  return big_finish(v);
}

ot_value oti_integer_from_leb(ot_state* rt, const unsigned char* bytes, size_t length) {
  size_t count = length / 4 + 2;
  ot_value v = big_new(rt, count);
  if (!v) return 0;
  digit* digits = big(v)->digits;
  memset(digits, 0, count * sizeof(digit));
  digit sign = length && bytes[length - 1] & 64 ? UINT32_MAX : 0;
  for (size_t bit = 0; bit < count * DIGIT_BITS; bit += 7) {
    digit part = bit / 7 < length ? bytes[bit / 7] & 127 : sign & 127;
    size_t at = bit / DIGIT_BITS;
    unsigned shift = bit % DIGIT_BITS;
    digits[at] |= part << shift;
    if (shift > DIGIT_BITS - 7 && at + 1 < count) digits[at + 1] |= part >> (DIGIT_BITS - shift);
  }
  return big_finish(v);
}

void oti_put_integer(oti_out* out, ot_value v) {
  int64_t word;
  if (oti_integer_int64(v, &word)) {
    oti_putf(out, "%" PRId64, word);
    return;
  }
  const oti_integer_obj* o = big(v);
  size_t count = o->count;
  bool negative = o->digits[count - 1] >> (DIGIT_BITS - 1);
  if (negative) oti_puts(out, "-");
  /* The magnitude, as bytes, to divide until nothing is left. */
  oti_out left = {0};
  digit carry = negative;
  for (size_t i = 0; i < count; i++) {
    digit d = negative ? ~o->digits[i] + carry : o->digits[i];
    carry = d < carry;
    oti_put(&left, (const char*)&d, sizeof(d));
  }
  out->failed |= left.failed;
  size_t start = out->length;
  while (!out->failed && count) {
    digit part = 0;
    for (size_t i = count; i-- > 0;) {
      digit d;
      memcpy(&d, left.bytes + i * sizeof(d), sizeof(d));
      two_digits t = (two_digits)part << DIGIT_BITS | d;
      d = (digit)(t / 1000000000);
      part = (digit)(t % 1000000000);
      memcpy(left.bytes + i * sizeof(d), &d, sizeof(d));
      if (!d && i == count - 1) count--;
    }
    for (unsigned k = 0; k < 9 && (count || part); k++, part /= 10)
      oti_put(out, &"0123456789"[part % 10], 1);
  }
  oti_out_free(&left);
  if (out->failed) return;
  /* The decimal digits came lowest first. */
  for (size_t a = start, b = out->length; a + 1 < b; a++) {
    char c = out->bytes[a];
    out->bytes[a] = out->bytes[--b];
    out->bytes[b] = c;
  }
}

/* --- Comparisons ---------------------------------------------------------- */

static int compare_digits(const view* a, const view* b) {
  digit sign = extension(a);
  if (sign != extension(b)) return sign ? -1 : 1;
  if (a->count != b->count) return (a->count < b->count) == !sign ? -1 : 1;
  for (size_t i = a->count; i-- > 0;)
    if (a->digits[i] != b->digits[i]) return a->digits[i] < b->digits[i] ? -1 : 1;
  return 0;
}

int oti_integer_compare(ot_value a, ot_value b) {
  int64_t x, y;
  if (oti_integer_int64(a, &x) && oti_integer_int64(b, &y)) return x < y ? -1 : x > y;
  view v, w;
  look(&v, a);
  look(&w, b);
  return compare_digits(&v, &w);
}

/* Compare integers without rounding them through double. Two means unordered. */
int oti_integer_real(ot_value integer, double real) {
  if (isnan(real)) return 2;
  if (isinf(real)) return real > 0 ? -1 : 1;
  double whole = trunc(real);
  int64_t n;
  if (oti_integer_int64(integer, &n) && fabs(real) < 0x1p62) {
    int64_t m = (int64_t)whole;
    return n != m ? (n < m ? -1 : 1) : whole < real ? -1 : whole > real;
  }
  digit digits[REAL_DIGITS];
  view a, b = {.digits = digits, .count = real_digits(whole, digits)};
  look(&a, integer);
  int order = compare_digits(&a, &b);
  return order ? order : whole < real ? -1 : whole > real;
}

bool oti_integer_equal(ot_value a, ot_value b) {
  if (a == b) return true;
  /* One that is a tagged word has no other form. */
  if (ot_is_int(a) || ot_is_int(b)) return false;
  return big(a)->count == big(b)->count &&
         !memcmp(big(a)->digits, big(b)->digits, big(a)->count * sizeof(digit));
}

uint64_t oti_integer_hash(ot_value v) {
  uint64_t h = 0xcbf29ce484222325u;
  for (size_t i = 0; i < big(v)->count; i++) h = (h ^ big(v)->digits[i]) * 0x100000001b3u;
  return h;
}

/* --- Arithmetic ----------------------------------------------------------- */

static ot_value big_sum(ot_state* rt, ot_value live[2], bool subtract) {
  view a, b;
  look(&a, live[0]);
  look(&b, live[1]);
  ot_value v = big_new(rt, (a.count > b.count ? a.count : b.count) + 1);
  if (!v) return 0;
  look(&a, live[0]);
  look(&b, live[1]);
  digit flip = subtract ? UINT32_MAX : 0;
  two_digits carry = subtract;
  for (size_t i = 0; i < big(v)->count; i++) {
    carry += (two_digits)digit_at(&a, i) + (digit_at(&b, i) ^ flip);
    big(v)->digits[i] = (digit)carry;
    carry >>= DIGIT_BITS;
  }
  return big_finish(v);
}

static ot_value big_product(ot_state* rt, ot_value live[2]) {
  view a, b;
  look(&a, live[0]);
  look(&b, live[1]);
  ot_value v = big_new(rt, a.count + b.count);
  if (!v) return 0;
  look(&a, live[0]);
  look(&b, live[1]);
  digit* to = big(v)->digits;
  digits_multiply(to, a.digits, a.count, b.digits, b.count);
  /* That took them for unsigned, which a negative one's top bit isn't. */
  if (extension(&a)) digits_subtract(to + a.count, to + a.count, b.digits, b.count);
  if (extension(&b)) digits_subtract(to + b.count, to + b.count, a.digits, a.count);
  return big_finish(v);
}

/* A number's magnitude in to, and how many digits that has. */
static size_t magnitude(digit* to, const view* w) {
  size_t n = w->count;
  if (extension(w)) digits_negate(to, w->digits, n);
  else memcpy(to, w->digits, n * sizeof(digit));
  while (n > 1 && !to[n - 1]) n--;
  return n;
}

/* The quotient, rounded to zero, or the remainder, which has the sign of the
 * first number. The second isn't zero. */
static ot_value big_division(ot_state* rt, ot_value live[3], bool remainder) {
  view a, b;
  look(&a, live[0]);
  look(&b, live[1]);
  /* Working space: both magnitudes, and a quotient nobody asked for. */
  size_t room = a.count + 1;
  live[2] = oti_bytes_new(rt, (2 * room + b.count) * sizeof(digit));
  if (!live[2]) return 0;
  ot_value v = big_new(rt, (remainder ? b.count : a.count) + 2);
  if (!v) return 0;
  look(&a, live[0]);
  look(&b, live[1]);
  digit *left = (digit*)(void*)oti_bytes_data(live[2]), *by = left + 2 * room;
  digit* to = big(v)->digits;
  size_t an = magnitude(left, &a), bn = magnitude(by, &b), count = big(v)->count;
  memset(to, 0, count * sizeof(digit));
  if (an < bn) {
    if (remainder) memcpy(to, left, an * sizeof(digit));
  } else {
    unsigned shift = (unsigned)__builtin_clz(by[bn - 1]);
    if (shift) {
      digits_shift_left(by, by, bn, shift);
      digit above = digits_shift_left(left, left, an, shift);
      if (above) left[an++] = above;
    }
    digits_divide(remainder ? left + room : to, left, an, by, bn);
    if (remainder && shift) digits_shift_right(to, left, bn, shift, 0);
    else if (remainder) memcpy(to, left, bn * sizeof(digit));
  }
  if (extension(&a) != (remainder ? 0 : extension(&b))) digits_negate(to, to, count);
  return big_finish(v);
}

static ot_value big_bits(ot_state* rt, ot_value live[2], char op) {
  view a, b;
  look(&a, live[0]);
  look(&b, live[1]);
  ot_value v = big_new(rt, a.count > b.count ? a.count : b.count);
  if (!v) return 0;
  look(&a, live[0]);
  look(&b, live[1]);
  for (size_t i = 0; i < big(v)->count; i++) {
    digit x = digit_at(&a, i), y = digit_at(&b, i);
    big(v)->digits[i] = op == '&' ? x & y : op == '|' ? x | y : x ^ y;
  }
  return big_finish(v);
}

/* The answer for 64-bit integers, or false when it isn't one itself. */
static bool small_arithmetic(char op, int64_t a, int64_t b, int64_t* out) {
  switch (op) {
    case '+': return !__builtin_add_overflow(a, b, out);
    case '-': return !__builtin_sub_overflow(a, b, out);
    case '*': return !__builtin_mul_overflow(a, b, out);
    case '/':
      if (a == INT64_MIN && b == -1) return false;
      *out = a / b;
      return true;
    case '%': *out = b == -1 ? 0 : a % b; return true;
    case '&': *out = a & b; return true;
    case '|': *out = a | b; return true;
    default: *out = a ^ b; return true;
  }
}

ot_value oti_integer_arithmetic(ot_state* rt, char op, ot_value a, ot_value b) {
  int64_t x, y, n;
  if (oti_integer_int64(a, &x) && oti_integer_int64(b, &y) && small_arithmetic(op, x, y, &n))
    return oti_integer(rt, n);
  ot_value live[] = {a, b, OT_NIL}, result;
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, live, 3);
  switch (op) {
    case '+':
    case '-': result = big_sum(rt, live, op == '-'); break;
    case '*': result = big_product(rt, live); break;
    case '/':
    case '%': result = big_division(rt, live, op == '%'); break;
    default: result = big_bits(rt, live, op); break;
  }
  oti_roots_pop(&rt->heap, &roots);
  return result;
}

/* a / b to the nearest double, when it isn't an integer. */
static bool divide_real(ot_state* rt, ot_value live[2], double* real) {
  const int64_t exact = (int64_t)1 << 53;
  int64_t x, y;
  if (oti_integer_int64(live[0], &x) && oti_integer_int64(live[1], &y) && x >= -exact &&
      x <= exact && y >= -exact && y <= exact) {
    *real = (double)x / (double)y;
    return true;
  }
  /* Scale a so the quotient has at least 64 bits. Setting its last bit when
   * there's a remainder then makes it round the right way. */
  view a, b;
  look(&a, live[0]);
  look(&b, live[1]);
  size_t digits = b.count + 3 > a.count ? b.count + 3 - a.count : 0;
  live[0] = oti_integer_shift(rt, live[0], (int64_t)digits * DIGIT_BITS);
  if (!live[0]) return false;
  ot_value rest = oti_integer_arithmetic(rt, '%', live[0], live[1]);
  if (!rest) return false;
  bool inexact = rest != ot_int(0);
  live[0] = oti_integer_arithmetic(rt, '/', live[0], live[1]);
  /* The last bit of its magnitude, so a negative one goes down. */
  if (live[0] && inexact && oti_integer_value(live[0]) < 0)
    live[0] = oti_integer_arithmetic(rt, '-', live[0], ot_int(1));
  if (live[0] && inexact) live[0] = oti_integer_arithmetic(rt, '|', live[0], ot_int(1));
  if (!live[0]) return false;
  view q;
  int exponent;
  look(&q, live[0]);
  double f = fraction(&q, &exponent);
  *real = ldexp(f, exponent - (int)digits * DIGIT_BITS);
  return true;
}

bool oti_integer_divide(ot_state* rt, ot_value a, ot_value b, ot_value* exact, double* real) {
  ot_value live[] = {a, b};
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, live, 2);
  ot_value rest = oti_integer_arithmetic(rt, '%', a, b);
  bool ok = rest != 0;
  *exact = OT_NIL;
  if (rest == ot_int(0)) ok = (*exact = oti_integer_arithmetic(rt, '/', live[0], live[1])) != 0;
  else if (ok) ok = divide_real(rt, live, real);
  oti_roots_pop(&rt->heap, &roots);
  return ok;
}

ot_value oti_integer_shift(ot_state* rt, ot_value v, int64_t shift) {
  view a;
  look(&a, v);
  digit sign = extension(&a);
  if (v == ot_int(0) || !shift) return v;
  bool left = shift > 0;
  uint64_t distance = left ? (uint64_t)shift : 0 - (uint64_t)shift;
  if (left ? distance > MAX_DIGITS * DIGIT_BITS : distance / DIGIT_BITS >= a.count)
    return left ? oti_fail(rt, "integer too large") : ot_int(sign ? -1 : 0);
  size_t whole = (size_t)(distance / DIGIT_BITS);
  unsigned part = (unsigned)(distance % DIGIT_BITS);
  oti_roots root;
  oti_roots_push(&rt->heap, &root, &v, 1);
  ot_value result = big_new(rt, left ? a.count + whole + 1 : a.count - whole);
  oti_roots_pop(&rt->heap, &root);
  if (!result) return 0;
  look(&a, v);
  digit* to = big(result)->digits;
  if (left) {
    memset(to, 0, whole * sizeof(digit));
    to += whole;
    to[a.count] = sign;
    if (part) to[a.count] = digits_shift_left(to, a.digits, a.count, part) | sign << part;
    else memcpy(to, a.digits, a.count * sizeof(digit));
  } else if (part) digits_shift_right(to, a.digits + whole, a.count - whole, part, sign);
  else memcpy(to, a.digits + whole, (a.count - whole) * sizeof(digit));
  return big_finish(result);
}

ot_value oti_integer_power(ot_state* rt, ot_value base, ot_value power) {
  if (power == ot_int(0) || base == ot_int(1)) return ot_int(1);
  if (base == ot_int(0)) return base;
  uint64_t exponent;
  bool fits = oti_integer_uint64(power, &exponent);
  if (base == ot_int(-1)) {
    ot_value odd = oti_integer_arithmetic(rt, '&', power, ot_int(1));
    return !odd ? 0 : ot_int(odd == ot_int(1) ? -1 : 1);
  }
  /* Two to this is already too big. */
  if (!fits || exponent > MAX_DIGITS * DIGIT_BITS) return oti_fail(rt, "integer too large");
  ot_value live[] = {base, ot_int(1)};
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, live, 2);
  for (;;) {
    if (exponent & 1) live[1] = oti_integer_arithmetic(rt, '*', live[1], live[0]);
    exponent >>= 1;
    if (!live[1] || !exponent) break;
    live[0] = oti_integer_arithmetic(rt, '*', live[0], live[0]);
    if (!live[0]) break;
  }
  oti_roots_pop(&rt->heap, &roots);
  return live[0] ? live[1] : 0;
}
