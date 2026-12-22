#include "internal.h"
#include <stdlib.h>
#include <string.h>

bool oti_subtype(ot_value child, ot_value parent) {
  while (oti_kind(child, K_CLASS)) {
    if (child == parent) return true;
    child = oti_as_class(child)->parent;
  }
  return false;
}

bool oti_classes_init(ot_state* rt) {
  if (rt->classes_ready) return true;
  static const char* names[C_COUNT] = {
      "Object",  "Number",  "Boolean",    "Character", "String",    "Symbol",         "Null",
      "Pair",    "Vector",  "Bytevector", "Hashtable", "Procedure", "TypeDescriptor", "Nil",
      "Keyword", "Pointer", "Port",       "CPointer",  "Other"};
  uint32_t saved = rt->current_namespace;
  rt->current_namespace = 0;
  bool ok = true;
  for (size_t i = 0; i < C_COUNT; i++) {
    if (rt->classes[i] == OT_NIL) {
      rt->classes[i] = oti_alloc(rt, K_CLASS, 4, OTI_BYTES(oti_class_obj, 4));
      if (!rt->classes[i]) {
        rt->classes[i] = OT_NIL;
        ok = false;
        break;
      }
      oti_class_obj* c = oti_as_class(rt->classes[i]);
      c->name = OT_NIL;
      c->parent = i ? rt->classes[C_OBJECT] : OT_NIL;
      c->layout = OT_NIL;
      c->owner = OT_NIL;
      c->abstract = i == C_OBJECT;
      c->builtin = true;
    }
    ot_value name = oti_intern(rt, K_SYMBOL, names[i], strlen(names[i]));
    if (!name) {
      ok = false;
      break;
    }
    oti_as_class(rt->classes[i])->name = name;
    ot_value owner = oti_intern(rt, K_SYMBOL, "otium.generic", 13);
    if (!owner) {
      ok = false;
      break;
    }
    oti_as_class(rt->classes[i])->owner = owner;
    uint32_t global = oti_global(rt, names[i], strlen(names[i]));
    if (global == UINT32_MAX) {
      ok = false;
      break;
    }
    oti_set_global(rt, global, rt->classes[i]);
  }
  rt->current_namespace = saved;
  rt->classes_ready = ok;
  return ok;
}

/* --- Method caches ----------------------------------------------------------
 *
 * Which method a call runs, and the next-method it gets, depend only on its
 * arguments' classes until a method or class changes, so generics and
 * next-methods remember their choices. A cache is an array data object: the
 * epoch it was made in, then rows of one class per argument, the procedure,
 * and its next-method, or nil when the method takes none. A row is found by
 * hashing the classes and holds one choice; the cache doubles when two
 * collide, up to CACHE_ROWS, and from then on the newer choice stays. */

enum { CACHE_ROWS = 64, CACHE_ARGUMENTS = 8 };

static size_t cache_row(const ot_value* types, size_t n, size_t rows) {
  uint32_t h = 0;
  for (size_t i = 0; i < n; i++) h = (h ^ object_identity(types[i])) * 0x9e3779b1u;
  return (h ^ (h >> 15)) & (rows - 1);
}

static size_t cache_rows(ot_value cache, size_t n) {
  return (oti_as_array_data(cache)->header.fields - 1) / (n + 2);
}

/* The row for types: its procedure is nil when the row is empty. */
static ot_value* cache_find(ot_value cache, const ot_value* types, size_t n) {
  return oti_as_array_data(cache)->items + 1 + (n + 2) * cache_row(types, n, cache_rows(cache, n));
}

static bool cache_fresh(ot_state* rt, ot_value cache) {
  return cache != OT_NIL &&
         oti_as_array_data(cache)->items[0] == ot_int((intptr_t)rt->dispatch_epoch);
}

/* Remember a choice: found holds the procedure and the next-method, rooted
 * by the caller, as is the callable in rt->stack[call]. The choice stands
 * even when there's no memory to remember it. */
static bool cache_store(ot_state* rt, size_t call, size_t n, const ot_value found[2]) {
  size_t rows = 2;
  ot_value old = oti_as_generic(rt->stack[call])->cache;
  if (cache_fresh(rt, old)) {
    ot_value types[CACHE_ARGUMENTS];
    for (size_t i = 0; i < n; i++) types[i] = oti_dispatch_type(rt, rt->stack[call + 1 + i]);
    rows = cache_rows(old, n);
    ot_value* row = cache_find(old, types, n);
    if (row[n] == OT_NIL || rows == CACHE_ROWS) {
      memcpy(row, types, n * sizeof(ot_value));
      row[n] = found[0];
      row[n + 1] = found[1];
      return true;
    }
    rows *= 2;
  }
  ot_value cache = oti_alloc(rt, K_ARRAY_DATA, (uint32_t)(1 + rows * (n + 2)), 0);
  if (!cache) return false;
  oti_as_array_data(cache)->items[0] = ot_int((intptr_t)rt->dispatch_epoch);
  old = oti_as_generic(rt->stack[call])->cache;
  if (cache_fresh(rt, old))
    for (size_t i = 0; i < rows / 2; i++) {
      const ot_value* from = oti_as_array_data(old)->items + 1 + (n + 2) * i;
      if (from[n] != OT_NIL) memcpy(cache_find(cache, from, n), from, (n + 2) * sizeof(ot_value));
    }
  ot_value types[CACHE_ARGUMENTS];
  for (size_t i = 0; i < n; i++) types[i] = oti_dispatch_type(rt, rt->stack[call + 1 + i]);
  ot_value* row = cache_find(cache, types, n);
  memcpy(row, types, n * sizeof(ot_value));
  row[n] = found[0];
  row[n + 1] = found[1];
  oti_as_generic(rt->stack[call])->cache = cache;
  return true;
}

/* Have Otium choose the method for the call of rt->stack[call]: found[0] is
 * its procedure, and found[1] its next-method, #f when no method is left, or
 * nil when it takes none. found is rooted. See %select-method in
 * core.ot. */
static bool select_method(ot_state* rt, size_t call, size_t count, ot_value found[2]) {
  uint32_t select = oti_binding_global(rt, 0, "%select-method", 14, false);
  if (select == UINT32_MAX) return oti_error(rt, "generics need the core library");
  size_t base = rt->sp;
  oti_push(rt, rt->stack[call]);
  oti_push(rt, oti_as_generic(rt->stack[call])->methods);
  for (size_t i = 0; i < count; i++) oti_push(rt, oti_dispatch_type(rt, rt->stack[call + 1 + i]));
  ot_value args = oti_pop_list(rt, base + 2), pair = 0;
  if (args) args = oti_cons(rt, args, OT_EMPTY);
  if (args) args = oti_cons(rt, rt->stack[base + 1], args);
  if (args) args = oti_cons(rt, rt->stack[base], args);
  if (args) pair = oti_call_list(rt, oti_global_value(rt, select), args);
  rt->sp = base;
  if (!pair) return false;
  if (!oti_kind(pair, K_PAIR)) return oti_error(rt, "invalid method choice");
  found[0] = oti_car(pair);
  found[1] = oti_cdr(pair);
  return true;
}

bool oti_generic_prepare(ot_state* rt, size_t call, size_t* count) {
  ot_value callable = rt->stack[call];
  size_t n = *count;
  if (n != oti_as_generic(callable)->arity)
    return oti_as_generic(callable)->name != OT_NIL
               ? oti_tagged_error(rt, "generic-call", "wrong-arity", "incorrect generic arity", 0,
                                  NULL)
               : oti_tagged_error(rt, "next-method", "wrong-arity", "incorrect next method arity",
                                  0, NULL);
  ot_value found[2] = {OT_NIL, OT_NIL}, cache = oti_as_generic(callable)->cache;
  if (n <= CACHE_ARGUMENTS && cache_fresh(rt, cache)) {
    ot_value types[CACHE_ARGUMENTS];
    for (size_t i = 0; i < n; i++) types[i] = oti_dispatch_type(rt, rt->stack[call + 1 + i]);
    const ot_value* row = cache_find(cache, types, n);
    size_t same = 0;
    while (same < n && row[same] == types[same]) same++;
    if (same == n) {
      found[0] = row[n];
      found[1] = row[n + 1];
    }
  }
  if (found[0] == OT_NIL) {
    oti_roots roots;
    oti_roots_push(&rt->heap, &roots, found, 2);
    bool ok = select_method(rt, call, n, found) &&
              (n > CACHE_ARGUMENTS || cache_store(rt, call, n, found));
    oti_roots_pop(&rt->heap, &roots);
    if (!ok) return false;
  }
  if (found[1] != OT_NIL) {
    /* Arguments need not end at the stack top; registers above them are dead. */
    size_t end = call + 2 + n;
    if (end > rt->stack_limit || !oti_stack(rt, end))
      return oti_error(rt, "VM stack limit exceeded");
    memmove(rt->stack + call + 2, rt->stack + call + 1, n * sizeof(ot_value));
    rt->stack[call + 1] = found[1];
    (*count)++;
    if (rt->sp < end) rt->sp = end;
  }
  rt->stack[call] = found[0];
  return true;
}

BUILTIN(class_dispatch_type) {
  if (!oti_classes_init(rt)) return 0;
  return oti_dispatch_type(rt, rt->stack[first]);
}

BUILTIN(class_subtype_p) {
  if (!oti_classes_init(rt)) return 0;
  ot_value child = rt->stack[first], parent = rt->stack[first + 1];
  if (!oti_kind(child, K_CLASS)) return oti_fail_type(rt, "class-subtype?", "a class", child);
  if (!oti_kind(parent, K_CLASS)) return oti_fail_type(rt, "class-subtype?", "a class", parent);
  return oti_subtype(child, parent) ? OT_TRUE : OT_FALSE;
}

/* (%make-generic name arity): a generic without methods. A next-method is one
 * too, with nil for a name. */
BUILTIN(class_make_generic) {
  size_t arity;
  if (!oti_natural(rt->stack[first + 1], &arity))
    return oti_fail(rt, "invalid generic declaration");
  ot_value generic = oti_alloc(rt, K_GENERIC, 3, OTI_BYTES(oti_generic_obj, 3));
  if (!generic) return 0;
  oti_generic_obj* g = oti_as_generic(generic);
  g->name = rt->stack[first];
  g->methods = OT_EMPTY;
  g->cache = OT_NIL;
  g->arity = arity;
  return generic;
}

/* (%generic-methods generic [methods]): its methods, as %select-method takes
 * them, and with methods, set them. */
BUILTIN(class_generic_methods) {
  if (!oti_kind(rt->stack[first], K_GENERIC))
    return oti_fail_type(rt, self->name, "a generic", rt->stack[first]);
  oti_generic_obj* g = oti_as_generic(rt->stack[first]);
  if (count == 2) {
    g->methods = rt->stack[first + 1];
    rt->dispatch_epoch++;
  }
  return g->methods;
}

/* A next-method doesn't count as one. */
BUILTIN(class_generic_p) {
  ot_value v = rt->stack[first];
  return ot_bool(oti_kind(v, K_GENERIC) && oti_as_generic(v)->name != OT_NIL);
}

BUILTIN(class_generic_arity) {
  if (!oti_kind(rt->stack[first], K_GENERIC))
    return oti_fail_type(rt, self->name, "a generic", rt->stack[first]);
  return ot_int((intptr_t)oti_as_generic(rt->stack[first])->arity);
}

/* The class's name qualified by its owner, as in user/Point. */
BUILTIN(class_type_name) {
  if (!oti_kind(rt->stack[first], K_CLASS))
    return oti_fail_type(rt, "type-name", "a type descriptor", rt->stack[first]);
  oti_class_obj* c = oti_as_class(rt->stack[first]);
  oti_span parts[] = {{(const char*)oti_bytes_data(c->owner), oti_bytes_length(c->owner)},
                      {"/", 1},
                      {(const char*)oti_bytes_data(c->name), oti_bytes_length(c->name)}};
  return oti_intern_join(rt, K_SYMBOL, parts, 3);
}

const oti_builtin_def oti_class_builtins[] = {
    {"class?", 1, 1, oti_kind_p, .op = K_CLASS},
    {"dispatch-type", 1, 1, class_dispatch_type},
    {"class-subtype?", 2, 2, class_subtype_p},
    {"generic?", 1, 1, class_generic_p},
    {"%make-generic", 2, 2, class_make_generic},
    {"%generic-methods", 1, 2, class_generic_methods},
    {"%generic-arity", 1, 1, class_generic_arity},
    {"type-name", 1, 1, class_type_name},
    {0},
};
