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

BUILTIN(support_string_append) { return oti_bytes_append(rt, K_STRING, first, count); }

BUILTIN(support_number_string) {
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
  return oti_kind(v, K_PARAM) || oti_kind(v, K_NEXT) || oti_kind(v, K_GENERIC) ||
         oti_kind(v, K_CLOSURE) || oti_kind(v, K_FOREIGN_FUNCTION) || oti_kind(v, K_NATIVE) ||
         (v & 255) == TAG_BUILTIN;
}

enum { IS_INT, IS_CHAR, IS_BOOLEAN, IS_LIST, IS_PROCEDURE };

/* Predicates that ask about more than an object's kind. */
BUILTIN(support_type_p) {
  ot_value v = rt->stack[first];
  switch (self->op) {
    case IS_INT: return ot_bool(ot_is_int(v));
    case IS_CHAR: return ot_bool((v & 255) == TAG_CHAR);
    case IS_BOOLEAN: return ot_bool(v == OT_TRUE || v == OT_FALSE);
    case IS_LIST: return ot_bool(proper(v));
    default: return ot_bool(oti_procedure(v));
  }
}

BUILTIN(support_eval) { return oti_eval_value(rt, rt->stack[first]); }

BUILTIN(support_read_string) { return oti_read_string(rt, rt->stack[first]); }

/* An unlocated output form becomes a located copy of its first pair, at the
 * input form's offset. The expander only passes the result on, so the copy
 * need not be the same pair. */
BUILTIN(support_expander_locate) {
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

BUILTIN(support_expander_invoke_macro) {
  if (rt->expanding && ++rt->expansion_calls > 1024) {
    oti_coded_error(rt, "E0111", "macro expansion limit exceeded");
    return 0;
  }
  ot_value macro = rt->stack[first];
  if (!oti_kind(macro, K_MACRO))
    return oti_fail_type(rt, "expander-invoke-macro", "a macro", macro);
  return oti_call_list(rt, oti_as_macro(macro)->expander, rt->stack[first + 1]);
}

BUILTIN(support_expander_fail) {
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

BUILTIN(support_expander_macro_var) {
  ot_value v = rt->stack[first];
  if (!oti_kind(v, K_SYMBOL)) return oti_fail_type(rt, "expander-macro-var", "a symbol", v);
  size_t n;
  const char* s = oti_text_bytes(v, &n);
  uint32_t index = oti_lookup_global(rt, s, n);
  return index != UINT32_MAX && rt->global_info[index].macro ? oti_global_value(rt, index)
                                                             : OT_FALSE;
}

BUILTIN(support_expander_local_name) {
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

BUILTIN(support_expander_qualify) {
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

BUILTIN(support_gensym) {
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

BUILTIN(support_string_symbol) {
  ot_value v = rt->stack[first];
  if (!oti_kind(v, K_STRING))
    return oti_fail_type(rt, "string->symbol", "a string (symbol also takes a symbol or keyword)",
                         v);
  size_t n;
  const char* s = oti_text_bytes(v, &n);
  return oti_intern(rt, K_SYMBOL, s, n);
}

BUILTIN(support_keyword) {
  ot_value v = rt->stack[first];
  if (oti_kind(v, K_KEYWORD)) return v;
  if (!oti_kind(v, K_STRING) && !oti_kind(v, K_SYMBOL))
    return oti_fail_type(rt, "keyword", "a string or symbol", v);
  size_t n;
  const char* s = oti_text_bytes(v, &n);
  oti_span parts[] = {{":", 1}, {s, n}};
  return oti_intern_join(rt, K_KEYWORD, parts, 2);
}

BUILTIN(support_symbol_string) {
  ot_value v = rt->stack[first];
  if (!oti_kind(v, K_SYMBOL)) return oti_fail_type(rt, "symbol->string", "a symbol", v);
  return oti_text_from(rt, K_STRING, v, 0, oti_bytes_length(v));
}

EXPORT_BUILTIN(oti_string_length_builtin) {
  ot_value v = rt->stack[first];
  if (!oti_kind(v, K_STRING)) return oti_fail_type(rt, "string-length", "a string", v);
  size_t n;
  const char* s = oti_text_bytes(v, &n);
  return ot_int((intptr_t)oti_utf8_count(s, n));
}

BUILTIN(support_string_ref) {
  ot_value v = rt->stack[first];
  if (!oti_kind(v, K_STRING)) return oti_fail_type(rt, "string-ref", "a string", v);
  if (!ot_is_int(rt->stack[first + 1]))
    return oti_fail_type(rt, "string-ref", "a string index", rt->stack[first + 1]);
  ot_value c = oti_string_get(v, rt->stack[first + 1], OT_NIL);
  return c == OT_NIL ? oti_fail(rt, "string index out of bounds") : c;
}

BUILTIN(support_substring) {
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
  size_t a = oti_utf8_offset(s, n, (size_t)start);
  size_t b = a + oti_utf8_offset(s + a, n - a, (size_t)(end - start));
  return oti_text_from(rt, K_STRING, v, a, b - a);
}

/* Bounded UTF-8 chunks, with a byte cursor: (text next-byte total-bytes).
 * Unlike substring this never rescans the prefix. No conversion of the source. */
BUILTIN(support_text_chunk) {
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
    {"text-chunk", 3, 3, support_text_chunk},
    {"symbol?", 1, 1, oti_kind_p, .op = K_SYMBOL},
    {"keyword?", 1, 1, oti_kind_p, .op = K_KEYWORD},
    {"string?", 1, 1, oti_kind_p, .op = K_STRING},
    {"boolean?", 1, 1, support_type_p, .op = IS_BOOLEAN},
    {"list?", 1, 1, support_type_p, .op = IS_LIST},
    {"procedure?", 1, 1, support_type_p, .op = IS_PROCEDURE},
    {"foreign?", 1, 1, oti_kind_p, .op = K_HOST_OBJECT},
    {"int?", 1, 1, support_type_p, .op = IS_INT},
    {"float?", 1, 1, oti_kind_p, .op = K_FLOAT},
    {"macro?", 1, 1, oti_kind_p, .op = K_MACRO},
    {"char?", 1, 1, support_type_p, .op = IS_CHAR},
    {"symbol->string", 1, 1, support_symbol_string},
    {"string->symbol", 1, 1, support_string_symbol},
    {"keyword", 1, 1, support_keyword},
    {"gensym", 0, 1, support_gensym},
    {"string-length", 1, 1, oti_string_length_builtin},
    {"string-ref", 2, 2, support_string_ref},
    {"substring", 2, 3, support_substring},
    {"expander-macro-var", 1, 1, support_expander_macro_var},
    {"expander-invoke-macro", 2, 2, support_expander_invoke_macro},
    {"expander-locate", 2, 2, support_expander_locate},
    {"expander-fail", 3, 3, support_expander_fail},
    {"expander-qualify", 1, 1, support_expander_qualify},
    {"expander-local-name", 1, 1, support_expander_local_name},
    {"string-append", 0, ANY, support_string_append},
    {"number->string", 1, 1, support_number_string},
    {"read-string", 1, 1, support_read_string},
    {"eval", 1, 1, support_eval, .id = B_EVAL},
    {0},
};
