#include "internal.h"
#include <stdlib.h>
#include <string.h>

static const char* type_name(ot_value value) {
  if (value == OT_NIL) return ":nil";
  if (value == OT_EMPTY) return ":null";
  if (value == OT_TRUE || value == OT_FALSE) return ":boolean";
  if (value == OT_EOF) return ":eof";
  if (ot_is_int(value)) return ":int";
  if ((value & 255) == TAG_CHAR) return ":char";
  if ((value & 255) == TAG_BUILTIN) return ":function";
  if (value_is_ptr(value)) switch (object_kind(value)) {
      case K_FLOAT: return ":float";
      case K_STRING: return ":string";
      case K_SYMBOL: return ":symbol";
      case K_KEYWORD: return ":keyword";
      case K_PAIR: return ":pair";
      case K_ARRAY: return ":array";
      case K_TABLE: return ":table";
      case K_BYTEVECTOR: return ":bytevector";
      case K_BUFFER: return ":buffer";
      case K_MACRO: return ":macro";
      case K_RECORD: return ":record";
      case K_RECORD_TYPE: return ":record-type";
      case K_INSTANCE: return ":instance";
      case K_PORT: return ":port";
      case K_RESTART: return ":restart";
      case K_PARAM: return ":param";
      case K_NEXT:
      case K_GENERIC:
      case K_CLOSURE:
      case K_FOREIGN_FUNCTION:
      case K_NATIVE: return ":function";
      case K_FOREIGN_LAYOUT: return ":foreign-layout";
      case K_POINTER: return ":pointer";
      case K_THREAD: return ":thread";
      case K_WAITQ: return ":wait-queue";
      default: break;
    }
  return ":native";
}

BUILTIN(reflection_eof_object) { return OT_EOF; }

BUILTIN(reflection_eof_object_p) { return rt->stack[first] == OT_EOF ? OT_TRUE : OT_FALSE; }

BUILTIN(reflection_type) {
  const char* name = type_name(rt->stack[first]);
  return oti_intern(rt, K_KEYWORD, name, strlen(name));
}

BUILTIN(reflection_current_ns) {
  const char* name = rt->namespaces[rt->current_namespace];
  return oti_intern(rt, K_SYMBOL, name, strlen(name));
}

/* (%binding-doc name): nil when name isn't bound where it's looked up from,
 * else a pair of the binding's namespace/name and its docstring or nil.
 * describe is in lib/otium/core.ot. */
BUILTIN(reflection_binding_doc) {
  ot_value value = rt->stack[first];
  if (!oti_kind(value, K_SYMBOL)) return oti_fail_type(rt, "describe", "a symbol", value);
  size_t n;
  const char* name = oti_text_bytes(value, &n);
  uint32_t index = oti_lookup_global(rt, name, n);
  if (index == UINT32_MAX || oti_unbound(oti_global_value(rt, index))) return OT_NIL;
  const oti_global_info* info = &rt->global_info[index];
  const char* space = rt->namespaces[info->space];
  size_t space_length = strlen(space), local_length = strlen(info->name);
  ot_value live[] = {OT_NIL, OT_NIL};
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, live, 2);
  oti_span parts[] = {{space, space_length}, {"/", 1}, {info->name, local_length}};
  live[0] = oti_text_join(rt, K_STRING, parts, 3);
  info = &rt->global_info[index];
  if (live[0] && info->doc.text) live[1] = oti_text(rt, K_STRING, info->doc.text, info->doc.length);
  ot_value result = 0;
  if (live[0] && live[1]) {
    result = oti_alloc(rt, K_PAIR, 2, 0);
    if (result) {
      oti_as_pair(result)->car = live[0];
      oti_as_pair(result)->cdr = live[1];
    }
  }
  oti_roots_pop(&rt->heap, &roots);
  return result;
}

const oti_builtin_def oti_reflection_builtins[] = {
    {"type", 1, 1, reflection_type},
    {"eof-object", 0, 0, reflection_eof_object},
    {"eof-object?", 1, 1, reflection_eof_object_p},
    {"buffer?", 1, 1, oti_kind_p, .op = K_BUFFER},
    {"current-ns", 0, 0, reflection_current_ns},
    {"%binding-doc", 1, 1, reflection_binding_doc},
    {0},
};
