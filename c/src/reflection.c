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
  oti_span parts[] = {{space, strlen(space)}, {"/", 1}, {info->name, info->length}};
  size_t base = rt->sp;
  if (!oti_push(rt, oti_text_join(rt, K_STRING, parts, 3))) return 0;
  const oti_documentation* doc = &rt->global_info[index].doc;
  ot_value text = doc->text ? oti_text(rt, K_STRING, doc->text, doc->length) : OT_NIL;
  ot_value name_string = rt->stack[base];
  rt->sp = base;
  return text ? oti_cons(rt, name_string, text) : 0;
}

/* An arity mask, as in procedure-arity-mask: bit n is set when n arguments
 * are accepted, and the mask is negative when any number above the required
 * count is. #f for anything but an Otium function or a builtin. */
static ot_value arity_mask(ot_state* rt, ot_value value) {
  unsigned low, high;
  bool any;
  if ((value & 255) == TAG_BUILTIN) {
    const oti_builtin_def* def = oti_builtin_defs[value >> 8];
    low = def->min;
    any = def->max == ANY;
    high = any ? low : def->max;
  } else {
    const oti_function* fn = oti_kind(value, K_CLOSURE) ? oti_closure_fn(rt, value) : NULL;
    if (!fn || fn->arity + fn->optional > 60) return OT_FALSE;
    low = (unsigned)fn->arity;
    high = (unsigned)(fn->arity + fn->optional);
    any = fn->rest;
  }
  if (any) return ot_int(-((intptr_t)1 << low));
  return ot_int((((intptr_t)1 << (high - low + 1)) - 1) << low);
}

/* (%cell-info cell [space]): [namespace name kind public? doc arity-mask value]
 * of a global, by number, where namespace is a number too. nil when it isn't
 * defined, or isn't in namespace space, and #f past the last global. */
BUILTIN(reflection_cell_info) {
  size_t cell, space = SIZE_MAX;
  if (!oti_natural(rt->stack[first], &cell))
    return oti_fail_type(rt, self->name, "a cell number", rt->stack[first]);
  if (count == 2 && !oti_natural(rt->stack[first + 1], &space))
    return oti_fail_type(rt, self->name, "a namespace number", rt->stack[first + 1]);
  if (cell >= rt->global_count) return OT_FALSE;
  const oti_global_info* info = &rt->global_info[cell];
  ot_value value = oti_global_value(rt, (uint32_t)cell);
  if ((count == 2 && info->space != space) || !info->defined || oti_unbound(value)) return OT_NIL;
  const char* kind = info->macro ? ":macro" : oti_procedure(value) ? ":function" : ":value";
  size_t base = rt->sp;
  oti_push(rt, value);
  oti_push(rt, ot_int((intptr_t)info->space));
  oti_push(rt, oti_text(rt, K_STRING, info->name, info->length));
  oti_push(rt, oti_name(rt, K_KEYWORD, kind));
  info = &rt->global_info[cell];
  oti_push(rt, ot_bool(!info->is_private));
  oti_push(rt, info->doc.text ? oti_text(rt, K_STRING, info->doc.text, info->doc.length) : OT_NIL);
  if (oti_failed(rt)) return 0;
  oti_push(rt, arity_mask(rt, rt->stack[base]));
  oti_push(rt, rt->stack[base]);
  ot_value result = oti_pop_array(rt, base + 1);
  rt->sp = base;
  return result;
}

/* Every namespace's name, in order of their numbers. */
BUILTIN(reflection_namespaces) {
  size_t base = rt->sp;
  for (size_t i = 0; i < rt->namespace_count; i++)
    oti_push(rt, oti_name(rt, K_SYMBOL, rt->namespaces[i]));
  return oti_pop_array(rt, base);
}

const oti_builtin_def oti_reflection_builtins[] = {
    {"type", 1, 1, reflection_type},
    {"eof-object", 0, 0, reflection_eof_object},
    {"eof-object?", 1, 1, reflection_eof_object_p},
    {"buffer?", 1, 1, oti_kind_p, .op = K_BUFFER},
    {"current-ns", 0, 0, reflection_current_ns},
    {"%binding-doc", 1, 1, reflection_binding_doc},
    {"%cell-info", 1, 2, reflection_cell_info},
    {"%namespace-list", 0, 0, reflection_namespaces},
    {0},
};
