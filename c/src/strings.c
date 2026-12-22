#include "internal.h"
#include <stdlib.h>
#include <ctype.h>
#include <string.h>

size_t oti_utf8_next(const char* s, size_t n, size_t p, uint32_t* cp) {
  unsigned char b = (unsigned char)s[p++];
  unsigned more = b < 128 ? 0 : b < 224 ? 1 : b < 240 ? 2 : 3;
  *cp = more ? b & ((1u << (6 - more)) - 1) : b;
  while (more-- && p < n) *cp = (*cp << 6) | ((unsigned char)s[p++] & 63);
  return p;
}

size_t oti_utf8_count(const char* s, size_t n) {
  size_t count = 0;
  uint32_t cp;
  for (size_t p = 0; p < n; count++) p = oti_utf8_next(s, n, p, &cp);
  return count;
}

size_t oti_utf8_offset(const char* s, size_t n, size_t index) {
  size_t p = 0;
  uint32_t cp;
  for (; index && p < n; index--) p = oti_utf8_next(s, n, p, &cp);
  return p;
}

/* Validate one scalar without reading beyond the requested slice. */
size_t oti_utf8_scalar(const unsigned char* s, size_t p, size_t end) {
  unsigned c = s[p];
  size_t width;
  if (c < 128) return p + 1;
  if (c >= 0xc2 && c <= 0xdf) width = 2;
  else if (c >= 0xe0 && c <= 0xef) width = 3;
  else if (c >= 0xf0 && c <= 0xf4) width = 4;
  else return 0;
  if (width > end - p) return 0;
  for (size_t j = 1; j < width; j++)
    if ((s[p + j] & 0xc0) != 0x80) return 0;
  if ((c == 0xe0 && s[p + 1] < 0xa0) || (c == 0xed && s[p + 1] >= 0xa0) ||
      (c == 0xf0 && s[p + 1] < 0x90) || (c == 0xf4 && s[p + 1] >= 0x90))
    return 0;
  return p + width;
}

size_t oti_utf8_invalid(const unsigned char* s, size_t start, size_t end) {
  for (size_t p = start; p < end;) {
    size_t next = oti_utf8_scalar(s, p, end);
    if (!next) return p;
    p = next;
  }
  return SIZE_MAX;
}

bool oti_utf8_valid(const unsigned char* s, size_t n) {
  return oti_utf8_invalid(s, 0, n) == SIZE_MAX;
}

size_t oti_utf8_encode(uint32_t cp, char bytes[4]) {
  if (cp < 128) {
    bytes[0] = (char)cp;
    return 1;
  }
  unsigned n = cp < 2048 ? 2 : cp < 65536 ? 3 : 4;
  for (unsigned i = n - 1; i; i--) {
    bytes[i] = (char)(128 | (cp & 63));
    cp >>= 6;
  }
  bytes[0] = (char)((n == 2 ? 192 : n == 3 ? 224 : 240) | cp);
  return n;
}

char* oti_strndup(ot_state* rt, const char* s, size_t n) {
  char* copy = n < SIZE_MAX ? malloc(n + 1) : NULL;
  if (!copy) {
    oti_error(rt, "out of host memory");
    return NULL;
  }
  memcpy(copy, s, n);
  copy[n] = 0;
  return copy;
}

ot_value oti_string_get(ot_value string, ot_value key, ot_value fallback) {
  if (!ot_is_int(key) || ot_to_int(key) < 0) return fallback;
  size_t n;
  const char* s = oti_text_bytes(string, &n);
  size_t at = oti_utf8_offset(s, n, (size_t)ot_to_int(key));
  if (at == n) return fallback;
  uint32_t cp;
  oti_utf8_next(s, n, at, &cp);
  return ((ot_value)cp << 8) | TAG_CHAR;
}

static char* display(ot_state* rt, size_t first, size_t count, size_t* length) {
  char* bytes = NULL;
  FILE* stream = open_memstream(&bytes, length);
  if (!stream) {
    oti_fail(rt, "cannot allocate display buffer");
    return NULL;
  }
  for (size_t i = 0; i < count; i++) ot_print(rt, stream, rt->stack[first + i]);
  bool ok = !ferror(stream);
  if (fclose(stream)) ok = false;
  if (!ok) {
    free(bytes);
    oti_fail(rt, "cannot format value");
    return NULL;
  }
  return bytes;
}

static bool append_buffer(ot_state* rt, ot_value* buffer, const char* bytes, size_t n) {
  oti_buffer_obj* info = oti_as_buffer(*buffer);
  if (n > SIZE_MAX - info->length) return oti_error(rt, "buffer too large");
  size_t needed = info->length + n;
  if (needed > info->capacity) {
    size_t capacity = info->capacity < 32 ? 32 : info->capacity;
    while (capacity < needed) {
      if (capacity > SIZE_MAX / 2) {
        capacity = needed;
        break;
      }
      capacity *= 2;
    }
    oti_roots roots;
    oti_roots_push(&rt->heap, &roots, buffer, 1);
    ot_value data = oti_alloc(rt, K_BUFFER_DATA, 0, capacity);
    oti_roots_pop(&rt->heap, &roots);
    if (!data) return false;
    info = oti_as_buffer(*buffer);
    if (info->length)
      memcpy(oti_as_buffer_data(data)->bytes, oti_as_buffer_data(info->data)->bytes, info->length);
    info->data = data;
    info->capacity = capacity;
  }
  if (n) memcpy(oti_as_buffer_data(info->data)->bytes + info->length, bytes, n);
  info->length = needed;
  info->characters += oti_utf8_count(bytes, n);
  return true;
}

BUILTIN(string_str) {
  size_t n;
  char* bytes = display(rt, first, count, &n);
  if (!bytes) return 0;
  ot_value result = oti_text(rt, K_STRING, bytes, n);
  free(bytes);
  return result;
}

BUILTIN(string_buffer) {
  size_t n;
  char* bytes = display(rt, first, count, &n);
  if (!bytes) return 0;
  ot_value result = oti_alloc(rt, K_BUFFER, 1, OTI_BYTES(oti_buffer_obj, 1));
  if (result && !append_buffer(rt, &result, bytes, n)) result = 0;
  free(bytes);
  return result;
}

BUILTIN(string_buffer_push) {
  if (!oti_kind(rt->stack[first], K_BUFFER))
    return oti_fail_type(rt, "buffer-push!", "a buffer", rt->stack[first]);
  size_t n;
  char* bytes = display(rt, first + 1, count - 1, &n);
  if (!bytes) return 0;
  ot_value result = rt->stack[first];
  if (!append_buffer(rt, &result, bytes, n)) result = 0;
  free(bytes);
  return result;
}

BUILTIN(string_lt) {
  bool result = true;
  for (size_t i = 0; i < count; i++) {
    if (!oti_kind(rt->stack[first + i], K_STRING))
      return oti_fail_type(rt, "string<?", "a string", rt->stack[first + i]);
    if (i) {
      size_t a, b;
      const char *x = oti_text_bytes(rt->stack[first + i - 1], &a),
                 *y = oti_text_bytes(rt->stack[first + i], &b);
      int order = memcmp(x, y, a < b ? a : b);
      result &= order < 0 || (!order && a < b);
    }
  }
  return result ? OT_TRUE : OT_FALSE;
}

BUILTIN(string_buffer_string) {
  ot_value value = rt->stack[first];
  if (!oti_kind(value, K_BUFFER)) return oti_fail_type(rt, "buffer->string", "a buffer", value);
  size_t n = oti_as_buffer(value)->length;
  return oti_text_from(rt, K_STRING, n ? oti_as_buffer(value)->data : OT_NIL, 0, n);
}

/* The text of a string, symbol or keyword without a keyword's leading colon. */
static const char* string_name_text(ot_state* rt, const char* who, ot_value value, size_t* n) {
  if (!oti_kind(value, K_STRING) && !oti_kind(value, K_SYMBOL) && !oti_kind(value, K_KEYWORD)) {
    oti_type_error(rt, who, "a string, symbol or keyword", value);
    return NULL;
  }
  const char* bytes = oti_text_bytes(value, n);
  if (oti_kind(value, K_KEYWORD)) {
    bytes++;
    (*n)--;
  }
  return bytes;
}

BUILTIN(string_name) {
  ot_value value = rt->stack[first];
  size_t n;
  const char* bytes = string_name_text(rt, "name", value, &n);
  if (!bytes) return 0;
  return oti_text_from(rt, K_STRING, value, oti_kind(value, K_KEYWORD) ? 1 : 0, n);
}

BUILTIN(string_symbol) {
  ot_value value = rt->stack[first];
  size_t n;
  const char* bytes = string_name_text(rt, "symbol", value, &n);
  if (!bytes) return 0;
  return oti_kind(value, K_SYMBOL) ? value : oti_intern(rt, K_SYMBOL, bytes, n);
}

BUILTIN(string_to_list) {
  ot_value value = rt->stack[first];
  if (!oti_kind(value, K_STRING)) return oti_fail_type(rt, "string->list", "a string", value);
  ot_value roots[3] = {value, OT_EMPTY, OT_EMPTY};
  oti_roots root;
  oti_roots_push(&rt->heap, &root, roots, 3);
  size_t n;
  oti_text_bytes(value, &n);
  for (size_t at = 0; at < n;) {
    size_t ignored;
    uint32_t cp;
    at = oti_utf8_next(oti_text_bytes(roots[0], &ignored), n, at, &cp);
    ot_value pair = oti_alloc(rt, K_PAIR, 2, 0);
    if (!pair) {
      roots[1] = 0;
      break;
    }
    oti_as_pair(pair)->car = ((ot_value)cp << 8) | TAG_CHAR;
    oti_as_pair(pair)->cdr = OT_EMPTY;
    if (roots[1] == OT_EMPTY) roots[1] = pair;
    else oti_as_pair(roots[2])->cdr = pair;
    roots[2] = pair;
  }
  ot_value result = roots[1];
  oti_roots_pop(&rt->heap, &root);
  return result;
}

BUILTIN(string_to_number) {
  ot_value value = rt->stack[first];
  if (!oti_kind(value, K_STRING)) return oti_fail_type(rt, "string->number", "a string", value);
  size_t n;
  const char* bytes = oti_text_bytes(value, &n);
  while (n && isspace((unsigned char)*bytes)) {
    bytes++;
    n--;
  }
  while (n && isspace((unsigned char)bytes[n - 1])) n--;
  if (!n) return OT_NIL;
  for (size_t i = 0; i < n; i++)
    if (isspace((unsigned char)bytes[i]) || strchr(";()[]{}\"'`,", bytes[i]) || !bytes[i])
      return OT_NIL;
  oti_reader reader;
  oti_reader_init(&reader, bytes, n, 1024 * 1024);
  oti_ast* form = oti_reader_one(&reader);
  ot_value result = OT_NIL;
  if (form && !reader.error) {
    if (form->kind == AST_INT && form->as.integer >= INTPTR_MIN / 2 &&
        form->as.integer <= INTPTR_MAX / 2)
      result = ot_int((intptr_t)form->as.integer);
    else if (form->kind == AST_FLOAT) result = oti_float(rt, form->as.real);
  }
  oti_reader_destroy(&reader);
  return result;
}

BUILTIN(string_integer_char) {
  ot_value value = rt->stack[first];
  if (!ot_is_int(value)) return oti_fail_type(rt, "integer->char", "an integer code point", value);
  intptr_t cp = ot_to_int(value);
  if (cp < 0 || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
    return oti_fail(rt, "invalid character code point");
  return ((ot_value)cp << 8) | TAG_CHAR;
}

enum { UPCASE, DOWNCASE, WHITESPACE, ALPHABETIC, NUMERIC };

/* What the char- builtins do with their character, by ASCII. */
BUILTIN(string_char) {
  ot_value value = rt->stack[first];
  if ((value & 255) != TAG_CHAR) return oti_fail_type(rt, self->name, "a character", value);
  uint32_t cp = (uint32_t)(value >> 8);
  bool lower = cp >= 'a' && cp <= 'z', upper = cp >= 'A' && cp <= 'Z';
  switch (self->op) {
    case UPCASE: return lower ? value - (32 << 8) : value;
    case DOWNCASE: return upper ? value + (32 << 8) : value;
    case WHITESPACE: return ot_bool(cp == ' ' || (cp >= 9 && cp <= 13));
    case ALPHABETIC: return ot_bool(lower || upper);
    default: return ot_bool(cp >= '0' && cp <= '9');
  }
}

BUILTIN(string_char_integer) {
  ot_value value = rt->stack[first];
  if ((value & 255) != TAG_CHAR) return oti_fail_type(rt, self->name, "a character", value);
  return ot_int((intptr_t)(value >> 8));
}

const oti_builtin_def oti_string_builtins[] = {
    {"str", 0, ANY, string_str},
    {"string<?", 2, ANY, string_lt},
    {"string->number", 1, 1, string_to_number},
    {"buffer", 0, 1, string_buffer},
    {"buffer-push!", 1, ANY, string_buffer_push},
    {"buffer->string", 1, 1, string_buffer_string},
    {"char->integer", 1, 1, string_char_integer},
    {"integer->char", 1, 1, string_integer_char},
    {"char-upcase", 1, 1, string_char, .op = UPCASE},
    {"char-downcase", 1, 1, string_char, .op = DOWNCASE},
    {"char-whitespace?", 1, 1, string_char, .op = WHITESPACE},
    {"char-alphabetic?", 1, 1, string_char, .op = ALPHABETIC},
    {"char-numeric?", 1, 1, string_char, .op = NUMERIC},
    {"name", 1, 1, string_name},
    {"symbol", 1, 1, string_symbol},
    {"string->list", 1, 1, string_to_list},
    {0},
};
