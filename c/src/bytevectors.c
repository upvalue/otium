#include "internal.h"
#include <string.h>

static bool byte(ot_value v) { return ot_is_int(v) && ot_to_int(v) >= 0 && ot_to_int(v) <= 255; }

static bool slice(ot_state* rt, size_t first, size_t count, size_t n, size_t* start, size_t* end) {
  *start = 0;
  *end = n;
  if ((count && !oti_natural(rt->stack[first], start)) ||
      (count > 1 && !oti_natural(rt->stack[first + 1], end)) || *start > *end || *end > n)
    return oti_error(rt, "invalid bytevector or string range");
  return true;
}

/* Whether the first argument is a bytevector. */
static bool bytes_target(ot_state* rt, const oti_builtin_def* self, size_t first) {
  return oti_kind(rt->stack[first], K_BYTEVECTOR) ||
         oti_type_error(rt, self->name, "a bytevector", rt->stack[first]);
}

BUILTIN(bytes_bytevector) {
  for (size_t i = 0; i < count; i++)
    if (!byte(rt->stack[first + i]))
      return oti_fail_type(rt, "bytevector", "a byte", rt->stack[first + i]);
  ot_value result = oti_bytes_new(rt, count);
  if (!result) return 0;
  unsigned char* dest = oti_bytes_data(result);
  for (size_t i = 0; i < count; i++) dest[i] = (unsigned char)ot_to_int(rt->stack[first + i]);
  return result;
}

BUILTIN(bytes_make) {
  size_t n;
  if (!oti_natural(rt->stack[first], &n) || (count == 2 && !byte(rt->stack[first + 1])))
    return oti_fail(rt, "invalid bytevector length or fill");
  unsigned fill = count == 2 ? (unsigned)ot_to_int(rt->stack[first + 1]) : 0;
  ot_value result = oti_bytes_new(rt, n);
  if (!result) return 0;
  memset(oti_bytes_data(result), fill, n);
  return result;
}

ot_value oti_bytes_append(ot_state* rt, uint32_t kind, size_t first, size_t count) {
  bool text = kind == K_STRING;
  size_t n = 0;
  for (size_t i = 0; i < count; i++) {
    ot_value v = rt->stack[first + i];
    if (!oti_kind(v, kind))
      return oti_fail_type(rt, text ? "string-append" : "bytevector-append",
                           text ? "a string" : "a bytevector", v);
    size_t add = oti_bytes_length(v);
    if (add > SIZE_MAX - n) return oti_fail(rt, text ? "string too large" : "bytevector too large");
    n += add;
  }
  ot_value result = oti_bytes_alloc(rt, kind, n);
  if (!result) return 0;
  unsigned char* dest = oti_bytes_data(result);
  for (size_t i = 0, offset = 0; i < count; i++) {
    ot_value v = rt->stack[first + i];
    size_t len = oti_bytes_length(v);
    memcpy(dest + offset, oti_bytes_data(v), len);
    offset += len;
  }
  return result;
}

BUILTIN(bytes_append) { return oti_bytes_append(rt, K_BYTEVECTOR, first, count); }

BUILTIN(bytes_string_utf8) {
  ot_value a = rt->stack[first];
  if (!oti_kind(a, K_STRING)) return oti_fail_type(rt, "string->utf8", "a string", a);
  size_t n = oti_bytes_length(a), start, end, bad = oti_utf8_invalid(oti_bytes_data(a), 0, n);
  if (bad != SIZE_MAX) return oti_decode_error(rt, bad);
  const char* s = (const char*)oti_bytes_data(a);
  if (!slice(rt, first + 1, count - 1, oti_utf8_count(s, n), &start, &end)) return 0;
  size_t lo = oti_utf8_offset(s, n, start);
  size_t hi = lo + oti_utf8_offset(s + lo, n - lo, end - start);
  return oti_text_from(rt, K_BYTEVECTOR, a, lo, hi - lo);
}

BUILTIN(bytes_length) {
  if (!bytes_target(rt, self, first)) return 0;
  return ot_int((intptr_t)oti_bytes_length(rt->stack[first]));
}

/* The index argument of bytevector-u8-ref and bytevector-u8-set!. */
static bool bytes_index(ot_state* rt, size_t first, size_t* index) {
  if (oti_natural(rt->stack[first + 1], index) && *index < oti_bytes_length(rt->stack[first]))
    return true;
  oti_fail(rt, "bytevector index out of bounds");
  return false;
}

BUILTIN(bytes_ref) {
  size_t index;
  if (!bytes_target(rt, self, first) || !bytes_index(rt, first, &index)) return 0;
  return ot_int(oti_bytes_data(rt->stack[first])[index]);
}

BUILTIN(bytes_set) {
  size_t index;
  if (!bytes_target(rt, self, first) || !bytes_index(rt, first, &index)) return 0;
  if (!byte(rt->stack[first + 2]))
    return oti_fail_type(rt, "bytevector-u8-set!", "a byte", rt->stack[first + 2]);
  oti_bytes_data(rt->stack[first])[index] = (unsigned char)ot_to_int(rt->stack[first + 2]);
  return OT_NIL;
}

BUILTIN(bytes_copy_mut) {
  if (!bytes_target(rt, self, first)) return 0;
  ot_value a = rt->stack[first], from = rt->stack[first + 2];
  size_t n = oti_bytes_length(a), at, start, end;
  if (!oti_kind(from, K_BYTEVECTOR))
    return oti_fail_type(rt, "bytevector-copy!", "a source bytevector", from);
  if (!oti_natural(rt->stack[first + 1], &at) || at > n)
    return oti_fail(rt, "bytevector destination out of bounds");
  if (!slice(rt, first + 3, count - 3, oti_bytes_length(from), &start, &end)) return 0;
  if (end - start > n - at) return oti_fail(rt, "bytevector destination too short");
  memmove(oti_bytes_data(a) + at, oti_bytes_data(from) + start, end - start);
  return OT_NIL;
}

EXPORT_BUILTIN(oti_bytes_copy_builtin) {
  if (!bytes_target(rt, self, first)) return 0;
  size_t start, end;
  if (!slice(rt, first + 1, count - 1, oti_bytes_length(rt->stack[first]), &start, &end)) return 0;
  return oti_text_from(rt, K_BYTEVECTOR, rt->stack[first], start, end - start);
}

BUILTIN(bytes_utf8_string) {
  if (!bytes_target(rt, self, first)) return 0;
  ot_value a = rt->stack[first];
  size_t start, end;
  if (!slice(rt, first + 1, count - 1, oti_bytes_length(a), &start, &end)) return 0;
  size_t bad = oti_utf8_invalid(oti_bytes_data(a), start, end);
  if (bad != SIZE_MAX) return oti_decode_error(rt, bad);
  return oti_text_from(rt, K_STRING, a, start, end - start);
}

const oti_builtin_def oti_bytes_builtins[] = {
    {"bytevector", 0, ANY, bytes_bytevector},
    {"bytevector?", 1, 1, oti_kind_p, .op = K_BYTEVECTOR},
    {"make-bytevector", 1, 2, bytes_make},
    {"bytevector-length", 1, 1, bytes_length},
    {"bytevector-u8-ref", 2, 2, bytes_ref},
    {"bytevector-u8-set!", 3, 3, bytes_set},
    {"bytevector-copy", 1, 3, oti_bytes_copy_builtin},
    {"bytevector-copy!", 3, 5, bytes_copy_mut},
    {"bytevector-append", 0, ANY, bytes_append},
    {"utf8->string", 1, 3, bytes_utf8_string},
    {"string->utf8", 1, 3, bytes_string_utf8},
    {0},
};
