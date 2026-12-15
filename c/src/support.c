#include "internal.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>
#include <math.h>

/* A symbol's serial follows its text and NUL, unaligned. */
uint64_t oti_symbol_id(ot_value v) {
  uint64_t id;
  memcpy(&id, oti_bytes_data(v) + oti_bytes_length(v) + 1, sizeof(id));
  return id;
}

void oti_symbol_set_id(ot_value v, uint64_t id) {
  memcpy(oti_bytes_data(v) + oti_bytes_length(v) + 1, &id, sizeof(id));
}

ot_value oti_intern(ot_state* rt, unsigned kind, const char* bytes, size_t n) {
  assert(kind == K_SYMBOL || kind == K_KEYWORD);
  ot_value found = oti_text_constant(rt, kind, 0, bytes, n);
  if (found) return found;
  /* The source may be in the moving heap. */
  char* copy = malloc(n ? n : 1);
  if (!copy) return oti_fail(rt, "out of host memory");
  memcpy(copy, bytes, n);
  ot_value v = oti_text(rt, kind, copy, n);
  free(copy);
  if (v && oti_constant(rt, v) == UINT32_MAX) return 0;
  return v;
}

static bool proper(ot_value v) {
  ot_value slow = v, fast = v;
  while (oti_kind(fast, K_PAIR)) {
    fast = oti_cdr(fast);
    if (!oti_kind(fast, K_PAIR)) break;
    fast = oti_cdr(fast);
    slow = oti_cdr(slow);
    if (fast == slow) return false;
  }
  return fast == OT_EMPTY;
}

size_t oti_utf8_next(const char* s, size_t n, size_t p, uint32_t* cp) {
  unsigned char b = (unsigned char)s[p++];
  unsigned more = b < 128 ? 0 : b < 224 ? 1 : b < 240 ? 2 : 3;
  *cp = more ? b & ((1u << (6 - more)) - 1) : b;
  while (more-- && p < n) *cp = (*cp << 6) | ((unsigned char)s[p++] & 63);
  return p;
}

static ot_value support_string_append(ot_state* rt, size_t first, size_t count) {
  size_t total = 0;
  for (size_t i = 0; i < count; i++) {
    if (!oti_kind(rt->stack[first + i], K_STRING))
      return oti_fail_type(rt, "string-append", "a string", rt->stack[first + i]);
    size_t n;
    oti_text_bytes(rt->stack[first + i], &n);
    if (n > SIZE_MAX - total - 1) return oti_fail(rt, "string too large");
    total += n;
  }
  char* joined = malloc(total + 1);
  if (!joined) return oti_fail(rt, "out of host memory");
  size_t offset = 0;
  for (size_t i = 0; i < count; i++) {
    size_t n;
    const char* s = oti_text_bytes(rt->stack[first + i], &n);
    memcpy(joined + offset, s, n);
    offset += n;
  }
  ot_value result = oti_text(rt, K_STRING, joined, total);
  free(joined);
  return result;
}

static ot_value support_number_string(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "number->string", count, 1, 1)) return 0;
  ot_value v = rt->stack[first];
  char buffer[128];
  int n;
  if (ot_is_int(v)) n = snprintf(buffer, sizeof(buffer), "%" PRIdPTR, ot_to_int(v));
  else if (oti_kind(v, K_FLOAT)) {
    n = (int)oti_format_float(oti_as_float(v)->value, buffer, sizeof(buffer));
  } else return oti_fail_type(rt, "number->string", "a number", v);
  return oti_text(rt, K_STRING, buffer, (size_t)n);
}

bool oti_procedure(ot_value v) {
  return oti_kind(v, K_PARAM) || oti_kind(v, K_NEXT) ||
         oti_kind(v, K_GENERIC) || oti_kind(v, K_CLOSURE) || oti_kind(v, K_FOREIGN_FUNCTION) ||
         oti_kind(v, K_NATIVE) || (v & 255) == TAG_BUILTIN;
}

/* One-argument type predicates. */
static ot_value support_type_p(ot_state* rt, const char* who, unsigned id, size_t first,
                               size_t count) {
  if (!oti_check_arity(rt, who, count, 1, 1)) return 0;
  ot_value v = rt->stack[first];
  bool result = false;
  switch (id) {
    case B_INT_P: result = ot_is_int(v); break;
    case B_FLOAT_P: result = oti_kind(v, K_FLOAT); break;
    case B_MACRO_P: result = oti_kind(v, K_MACRO); break;
    case B_CHAR_P: result = (v & 255) == TAG_CHAR; break;
    case B_SYMBOL_P: result = oti_kind(v, K_SYMBOL); break;
    case B_KEYWORD_P: result = oti_kind(v, K_KEYWORD); break;
    case B_STRING_P: result = oti_kind(v, K_STRING); break;
    case B_BOOLEAN_P: result = v == OT_TRUE || v == OT_FALSE; break;
    case B_LIST_P: result = proper(v); break;
    case B_PROCEDURE_P: result = oti_procedure(v); break;
    case B_FOREIGN_P: result = oti_kind(v, K_HOST_OBJECT); break;
  }
  return ot_bool(result);
}

static ot_value support_symbol_p(ot_state* rt, size_t first, size_t count) {
  return support_type_p(rt, "symbol?", B_SYMBOL_P, first, count);
}

static ot_value support_keyword_p(ot_state* rt, size_t first, size_t count) {
  return support_type_p(rt, "keyword?", B_KEYWORD_P, first, count);
}

static ot_value support_string_p(ot_state* rt, size_t first, size_t count) {
  return support_type_p(rt, "string?", B_STRING_P, first, count);
}

static ot_value support_boolean_p(ot_state* rt, size_t first, size_t count) {
  return support_type_p(rt, "boolean?", B_BOOLEAN_P, first, count);
}

static ot_value support_list_p(ot_state* rt, size_t first, size_t count) {
  return support_type_p(rt, "list?", B_LIST_P, first, count);
}

static ot_value support_procedure_p(ot_state* rt, size_t first, size_t count) {
  return support_type_p(rt, "procedure?", B_PROCEDURE_P, first, count);
}

static ot_value support_foreign_p(ot_state* rt, size_t first, size_t count) {
  return support_type_p(rt, "foreign?", B_FOREIGN_P, first, count);
}

static ot_value support_int_p(ot_state* rt, size_t first, size_t count) {
  return support_type_p(rt, "int?", B_INT_P, first, count);
}

static ot_value support_float_p(ot_state* rt, size_t first, size_t count) {
  return support_type_p(rt, "float?", B_FLOAT_P, first, count);
}

static ot_value support_macro_p(ot_state* rt, size_t first, size_t count) {
  return support_type_p(rt, "macro?", B_MACRO_P, first, count);
}

static ot_value support_char_p(ot_state* rt, size_t first, size_t count) {
  return support_type_p(rt, "char?", B_CHAR_P, first, count);
}

static ot_value support_eval(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "eval", count, 1, 1)) return 0;
  return oti_eval_value(rt, rt->stack[first]);
}

static ot_value support_read_string(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "read-string", count, 1, 1)) return 0;
  return oti_read_string(rt, rt->stack[first]);
}

/* An unlocated output form becomes a located copy of its first pair, at the
 * input form's offset. The expander only passes the result on, so the copy
 * need not be the same pair. */
static ot_value support_expander_locate(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "expander-locate", count, 2, 2)) return 0;
  size_t offset, ignored;
  if (!oti_pair_offset(rt->stack[first], &offset) || !oti_kind(rt->stack[first + 1], K_PAIR) ||
      oti_pair_offset(rt->stack[first + 1], &ignored))
    return rt->stack[first + 1];
  ot_value pair = oti_alloc(rt, K_PAIR, 2, OTI_LOCATED_PAIR_BYTES);
  if (!pair) return 0;
  ot_value to = rt->stack[first + 1];
  oti_as_pair(pair)->car = oti_car(to);
  oti_as_pair(pair)->cdr = oti_cdr(to);
  oti_pair_set_offset(pair, offset);
  return pair;
}

static ot_value support_expander_invoke_macro(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "expander-invoke-macro", count, 2, 2)) return 0;
  if (rt->expanding && ++rt->expansion_calls > 1024) {
    oti_coded_error(rt, "E0111", "macro expansion limit exceeded");
    return 0;
  }
  ot_value macro = rt->stack[first];
  if (!oti_kind(macro, K_MACRO))
    return oti_fail_type(rt, "expander-invoke-macro", "a macro", macro);
  return oti_call_list(rt, oti_as_macro(macro)->expander, rt->stack[first + 1]);
}

static ot_value support_expander_fail(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "expander-fail", count, 3, 3)) return 0;
  ot_value message = rt->stack[first + 1];
  if (!oti_kind(message, K_STRING)) return oti_fail(rt, "expansion error");
  size_t n;
  const char* s = oti_text_bytes(message, &n);
  (void)n;
  ot_value code = rt->stack[first];
  bool fresh = !oti_failed(rt);
  oti_error(rt, s);
  size_t offset;
  if (fresh && oti_pair_offset(rt->stack[first + 2], &offset)) oti_error_at(rt, offset);
  if (fresh && oti_kind(code, K_STRING)) {
    size_t length;
    const char* bytes = oti_text_bytes(code, &length);
    if (length < sizeof(rt->error.code)) {
      memcpy(rt->error.code, bytes, length);
      rt->error.code[length] = 0;
    }
  }
  return 0;
}

static ot_value support_expander_macro_var(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "expander-macro-var", count, 1, 1)) return 0;
  ot_value v = rt->stack[first];
  if (!oti_kind(v, K_SYMBOL)) return oti_fail_type(rt, "expander-macro-var", "a symbol", v);
  size_t n;
  const char* s = oti_text_bytes(v, &n);
  uint32_t index = oti_lookup_global(rt, s, n);
  return index != UINT32_MAX && rt->global_info[index].macro ? oti_global_value(rt, index)
                                                             : OT_FALSE;
}

static ot_value support_expander_local_name(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "expander-local-name", count, 1, 1)) return 0;
  ot_value v = rt->stack[first];
  if (!oti_kind(v, K_SYMBOL)) return oti_fail_type(rt, "expander-local-name", "a symbol", v);
  size_t n;
  const char* s = oti_text_bytes(v, &n);
  uint32_t index = oti_lookup_global(rt, s, n);
  if (oti_symbol_id(v)) return OT_FALSE;
  const char* slash = memchr(s, '/', n);
  if (!slash) return OT_FALSE;
  const char* bare = slash + 1;
  size_t length = n - (size_t)(bare - s);
  uint32_t local = oti_lookup_global(rt, bare, length);
  return index != UINT32_MAX && index == local ? oti_intern(rt, K_SYMBOL, bare, length) : OT_FALSE;
}

static ot_value support_expander_qualify(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "expander-qualify", count, 1, 1)) return 0;
  ot_value v = rt->stack[first];
  if (!oti_kind(v, K_SYMBOL)) return oti_fail_type(rt, "expander-qualify", "a symbol", v);
  size_t n;
  const char* s = oti_text_bytes(v, &n);
  uint32_t index = oti_lookup_global(rt, s, n);
  if (oti_symbol_id(v)) return OT_FALSE;
  uint32_t ns = index == UINT32_MAX ? rt->current_namespace : rt->global_info[index].space;
  if (index != UINT32_MAX) {
    s = rt->global_info[index].name;
    n = strlen(s);
  } else if (memchr(s, '/', n)) return v;
  const char* space = rt->namespaces[ns];
  oti_span parts[] = {{space, strlen(space)}, {"/", 1}, {s, n}};
  return oti_intern_join(rt, K_SYMBOL, parts, 3);
}

static ot_value support_gensym(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "gensym", count, 0, 1)) return 0;
  ot_value v = count ? rt->stack[first] : OT_NIL;
  if (count && !oti_kind(v, K_STRING) && !oti_kind(v, K_SYMBOL))
    return oti_fail_type(rt, "gensym", "a string or symbol prefix", v);
  size_t n = 1;
  const char* prefix = count ? oti_text_bytes(v, &n) : "g";
  uint64_t serial = ++rt->gensym_counter;
  if (!serial) return oti_fail(rt, "gensym counter exhausted");
  char digits[32];
  int written = snprintf(digits, sizeof(digits), "#%" PRIu64, serial);
  oti_span parts[] = {{prefix, n}, {digits, (size_t)written}};
  ot_value result = oti_text_join(rt, K_SYMBOL, parts, 2);
  if (result) oti_symbol_set_id(result, serial);
  return result;
}

static ot_value support_string_symbol(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "string->symbol", count, 1, 1)) return 0;
  ot_value v = rt->stack[first];
  if (!oti_kind(v, K_STRING))
    return oti_fail_type(rt, "string->symbol", "a string (symbol also takes a symbol or keyword)",
                         v);
  size_t n;
  const char* s = oti_text_bytes(v, &n);
  return oti_intern(rt, K_SYMBOL, s, n);
}

static ot_value support_keyword(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "keyword", count, 1, 1)) return 0;
  ot_value v = rt->stack[first];
  if (oti_kind(v, K_KEYWORD)) return v;
  if (!oti_kind(v, K_STRING) && !oti_kind(v, K_SYMBOL))
    return oti_fail_type(rt, "keyword", "a string or symbol", v);
  size_t n;
  const char* s = oti_text_bytes(v, &n);
  oti_span parts[] = {{":", 1}, {s, n}};
  return oti_intern_join(rt, K_KEYWORD, parts, 2);
}

static ot_value support_symbol_string(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "symbol->string", count, 1, 1)) return 0;
  ot_value v = rt->stack[first];
  if (!oti_kind(v, K_SYMBOL)) return oti_fail_type(rt, "symbol->string", "a symbol", v);
  return oti_text_from(rt, K_STRING, v, 0, oti_bytes_length(v));
}

ot_value oti_string_length_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "string-length", count, 1, 1)) return 0;
  ot_value v = rt->stack[first];
  if (!oti_kind(v, K_STRING)) return oti_fail_type(rt, "string-length", "a string", v);
  size_t n, length = 0;
  const char* s = oti_text_bytes(v, &n);
  uint32_t cp;
  for (size_t pos = 0; pos < n; length++) pos = oti_utf8_next(s, n, pos, &cp);
  return ot_int((intptr_t)length);
}

static ot_value support_string_ref(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "string-ref", count, 2, 2)) return 0;
  ot_value v = rt->stack[first];
  if (!oti_kind(v, K_STRING)) return oti_fail_type(rt, "string-ref", "a string", v);
  if (!ot_is_int(rt->stack[first + 1]))
    return oti_fail_type(rt, "string-ref", "a string index", rt->stack[first + 1]);
  ot_value c = oti_string_get(v, rt->stack[first + 1], OT_NIL);
  return c == OT_NIL ? oti_fail(rt, "string index out of bounds") : c;
}

static ot_value support_substring(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "substring", count, 2, 3)) return 0;
  ot_value v = rt->stack[first];
  if (!oti_kind(v, K_STRING)) return oti_fail_type(rt, "substring", "a string", v);
  size_t n;
  const char* s = oti_text_bytes(v, &n);
  if (!ot_is_int(rt->stack[first + 1]))
    return oti_fail_type(rt, "substring", "a string index", rt->stack[first + 1]);
  intptr_t start = ot_to_int(rt->stack[first + 1]);
  if (count == 3 && !ot_is_int(rt->stack[first + 2]))
    return oti_fail_type(rt, "substring", "a string index", rt->stack[first + 2]);
  intptr_t end = count == 3 ? ot_to_int(rt->stack[first + 2]) : INTPTR_MAX;
  if (start < 0) start = 0;
  if (end < start) end = start;
  size_t length = 0, a = n, b = n;
  uint32_t cp;
  for (size_t pos = 0; pos < n; length++) {
    size_t before = pos;
    pos = oti_utf8_next(s, n, pos, &cp);
    if (length == (size_t)start) a = before;
    if (length == (size_t)end) b = before;
  }
  if ((size_t)start == length) a = n;
  if ((size_t)end == length) b = n;
  return oti_text_from(rt, K_STRING, v, a, b - a);
}

/* Bounded UTF-8 chunks, with a byte cursor: (text next-byte total-bytes).
 * Unlike substring this never rescans the prefix. No conversion of the source. */
static ot_value support_text_chunk(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "text-chunk", count, 3, 3)) return 0;
  ot_value source = rt->stack[first];
  if (!(oti_kind(source, K_STRING) || oti_kind(source, K_SYMBOL) || oti_kind(source, K_KEYWORD)))
    return oti_fail_type(rt, "text-chunk", "a string, symbol or keyword", source);
  if (!ot_is_int(rt->stack[first + 1]))
    return oti_fail_type(rt, "text-chunk", "a byte offset", rt->stack[first + 1]);
  if (!ot_is_int(rt->stack[first + 2]))
    return oti_fail_type(rt, "text-chunk", "a byte budget", rt->stack[first + 2]);
  intptr_t offset = ot_to_int(rt->stack[first + 1]), budget = ot_to_int(rt->stack[first + 2]);
  size_t n = oti_bytes_length(source);
  if (offset < 0 || (size_t)offset > n || budget < 4 || budget > 4096)
    return oti_fail(rt, "invalid text chunk bounds (budget 4..4096)");
  const unsigned char* bytes = oti_bytes_data(source);
  if ((size_t)offset < n && (bytes[offset] & 0xc0) == 0x80)
    return oti_fail(rt, "text chunk offset splits a UTF-8 character");
  size_t end = (size_t)offset, limit = n - end < (size_t)budget ? n : end + (size_t)budget;
  uint32_t cp;
  while (end < limit) {
    size_t next = oti_utf8_next((const char*)bytes, n, end, &cp);
    if (next > limit) break;
    end = next;
  }
  ot_value live[] = {oti_text_from(rt, K_STRING, source, (size_t)offset, end - (size_t)offset),
                     OT_NIL};
  if (!live[0]) return 0;
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, live, 2);
  live[1] = oti_cons(rt, ot_int((intptr_t)n), OT_EMPTY);
  if (live[1]) live[1] = oti_cons(rt, ot_int((intptr_t)end), live[1]);
  if (live[1]) live[1] = oti_cons(rt, live[0], live[1]);
  ot_value result = live[1];
  oti_roots_pop(&rt->heap, &roots);
  return result;
}

const oti_builtin_def oti_support_builtins[] = {
    {B_TEXT_CHUNK, "text-chunk", support_text_chunk},
    {B_SYMBOL_P, "symbol?", support_symbol_p},
    {B_KEYWORD_P, "keyword?", support_keyword_p},
    {B_STRING_P, "string?", support_string_p},
    {B_BOOLEAN_P, "boolean?", support_boolean_p},
    {B_LIST_P, "list?", support_list_p},
    {B_PROCEDURE_P, "procedure?", support_procedure_p},
    {B_FOREIGN_P, "foreign?", support_foreign_p},
    {B_INT_P, "int?", support_int_p},
    {B_FLOAT_P, "float?", support_float_p},
    {B_MACRO_P, "macro?", support_macro_p},
    {B_CHAR_P, "char?", support_char_p},
    {B_SYMBOL_STRING, "symbol->string", support_symbol_string},
    {B_STRING_SYMBOL, "string->symbol", support_string_symbol},
    {B_KEYWORD, "keyword", support_keyword},
    {B_GENSYM, "gensym", support_gensym},
    {B_STRING_LENGTH, "string-length", oti_string_length_builtin},
    {B_STRING_REF, "string-ref", support_string_ref},
    {B_SUBSTRING, "substring", support_substring},
    {B_EXP_MACRO, "expander-macro-var", support_expander_macro_var},
    {B_EXP_INVOKE, "expander-invoke-macro", support_expander_invoke_macro},
    {B_EXP_LOCATE, "expander-locate", support_expander_locate},
    {B_EXP_FAIL, "expander-fail", support_expander_fail},
    {B_EXP_QUALIFY, "expander-qualify", support_expander_qualify},
    {B_EXP_LOCAL, "expander-local-name", support_expander_local_name},
    {B_STRING_APPEND, "string-append", support_string_append},
    {B_NUMBER_STRING, "number->string", support_number_string},
    {B_READ_STRING, "read-string", support_read_string},
    {B_EVAL, "eval", support_eval},
    {0, NULL, NULL},
};
