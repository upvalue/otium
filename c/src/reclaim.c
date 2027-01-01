#include "internal.h"
#include <stdlib.h>
#include <string.h>

void oti_free_function(oti_function* fn) {
  if (!fn) return;
  free(fn->code);
  free(fn->captures);
  free(fn->points);
  free(fn->name);
  free(fn);
}

/* A fresh function in the first free slot of the function table, in the
 * current namespace and source. */
uint32_t oti_new_function(ot_state* rt) {
  size_t id = rt->function_free;
  while (id < rt->function_count && rt->functions[id]) id++;
  if (id >= UINT32_MAX || !oti_grow(rt, (void**)&rt->functions, &rt->function_capacity, id + 1,
                                    sizeof(oti_function*))) {
    oti_error(rt, "too many functions");
    return UINT32_MAX;
  }
  oti_function* f = calloc(1, sizeof(*f));
  if (!f) {
    oti_error(rt, "out of host memory");
    return UINT32_MAX;
  }
  f->namespace = rt->current_namespace;
  f->source = rt->source;
  if (id == rt->function_count) rt->function_count++;
  rt->function_free = id + 1;
  rt->functions[id] = f;
  return (uint32_t)id;
}

/* Free a function no code refers to yet, as when compiling it failed. */
void oti_release_function(ot_state* rt, uint32_t id) {
  if (id >= rt->function_count) return;
  oti_free_function(rt->functions[id]);
  rt->functions[id] = NULL;
  if (id < rt->function_free) rt->function_free = id;
}

typedef struct {
  ot_value value;
  bool function;
} oti_reclaim_task;

typedef struct {
  ot_state* rt;
  unsigned char *functions, *constants;
  oti_reclaim_task* work;
  size_t count, capacity;
} oti_reclaim_mark;

static bool enqueue(oti_reclaim_mark* m, ot_value value, bool function) {
  if (!oti_grow(m->rt, (void**)&m->work, &m->capacity, m->count + 1, sizeof(oti_reclaim_task)))
    return false;
  m->work[m->count++] = (oti_reclaim_task){value, function};
  return true;
}

static bool bit_test(const unsigned char* bits, size_t i) {
  return (bits[i >> 3] & (1u << (i & 7))) != 0;
}

static void bit_set(unsigned char* bits, size_t i) {
  bits[i >> 3] |= (unsigned char)(1u << (i & 7));
}

static bool mark_function(oti_reclaim_mark* m, uint32_t id) {
  if (id >= m->rt->function_count || !m->rt->functions[id])
    return oti_error(m->rt, "invalid live function");
  if (bit_test(m->functions, id)) return true;
  bit_set(m->functions, id);
  return enqueue(m, id, true);
}

static bool reached(ot_value value) { return (object_info(value) & OTI_RECLAIM) != 0; }

static bool mark_value(oti_reclaim_mark* m, ot_value value) {
  if (!value_is_ptr(value)) return true;
#ifdef OTIUM_CHECK_KINDS
  /* A walk of every chunk and large object, so only in checking builds. */
  if (!oti_heap_contains(&m->rt->heap, value)) return oti_error(m->rt, "invalid live object");
#endif
  if (reached(value)) return true;
  object_header(value)->info |= OTI_RECLAIM;
  return enqueue(m, value, false);
}

static bool mark_constant(oti_reclaim_mark* m, uint32_t id) {
  if (id >= m->rt->constant_count || !m->rt->constant_state[id])
    return oti_error(m->rt, "invalid live constant");
  bit_set(m->constants, id);
  return mark_value(m, m->rt->constants[id]);
}

typedef struct {
  oti_reclaim_mark* mark;
  bool ok;
} oti_reclaim_visit;

#ifdef OTIUM_NATIVE
static bool mark_code_constant(void* mark, uint32_t id) { return mark_constant(mark, id); }
#endif

static void mark_root(void* context, ot_value* slot) {
  oti_reclaim_visit* v = context;
  if (v->ok) v->ok = mark_value(v->mark, *slot);
}

bool oti_reclaim(ot_state* rt) {
  if (rt->frame_count || rt->compiling || rt->evaluating || rt->eval_depth)
    return oti_error(rt, "code reclamation requires an evaluation boundary");
  /* Other threads may be running code, or compiling it, that only their
   * frames reach, so code is reclaimed only while one thread is left. */
  if (oti_thread_count(rt) > 1) return true;
  oti_reclaim_mark m = {.rt = rt};
  unsigned char local_functions[128] = {0}, local_constants[256] = {0};
  size_t fn_bytes = (rt->function_count + 8) / 8, const_bytes = (rt->constant_count + 8) / 8;
  m.functions = fn_bytes <= sizeof(local_functions) ? local_functions : calloc(fn_bytes, 1);
  m.constants = const_bytes <= sizeof(local_constants) ? local_constants : calloc(const_bytes, 1);
  bool ok = m.functions && m.constants;
  if (!ok) oti_error(rt, "out of host memory");
  for (oti_roots* root = rt->heap.roots; ok && root; root = root->previous) {
    if (root == &rt->constant_roots) continue;
    for (size_t i = 0; ok && i < root->count; i++) ok = mark_value(&m, root->slots[i]);
  }
  if (ok && rt->heap.hook) {
    oti_reclaim_visit visit = {&m, true};
    rt->heap.hook(rt->heap.hook_data, mark_root, &visit);
    ok = visit.ok;
  }
  for (size_t i = 0; ok && i < rt->permanent_constants; i++) ok = mark_constant(&m, (uint32_t)i);
  while (ok && m.count) {
    oti_reclaim_task task = m.work[--m.count];
    if (task.function) {
      oti_function* fn = rt->functions[task.value];
      for (size_t i = 0; ok && i < fn->count; i++) {
        oti_instruction in = fn->code[i];
        if (in.op == OP_CONST || in.op == OP_BR_EQK) ok = mark_constant(&m, oti_instruction_bc(in));
        else if (in.op == OP_CLOSURE) ok = mark_function(&m, oti_instruction_bc(in));
      }
    } else {
      if (oti_kind(task.value, K_CLOSURE)) {
#ifdef OTIUM_NATIVE
        if (rt->native_mode) ok = oti_native_mark_closure(rt, task.value, mark_code_constant, &m);
        else
#endif
          ok = mark_function(&m, oti_closure_function(task.value));
      }
      ot_value* fields = object_fields(task.value);
      for (size_t i = 0; ok && i < object_field_count(task.value); i++)
        ok = mark_value(&m, fields[i]);
    }
  }
  if (ok) {
    for (size_t i = 0; i < rt->constant_count; i++) {
      ot_value value = rt->constants[i];
      /* The intern table is weak: retain entries for symbols reachable
             * through user data as well as those referenced by live code. */
      if ((oti_kind(value, K_SYMBOL) || oti_kind(value, K_KEYWORD) || oti_kind(value, K_CLOSURE)) &&
          reached(value))
        bit_set(m.constants, i);
      if (!bit_test(m.constants, i)) {
        rt->constants[i] = OT_NIL;
        rt->constant_state[i] = 0;
      }
    }
#ifdef OTIUM_NATIVE
    if (rt->native_mode) oti_native_sweep(rt);
    else
#endif
      for (size_t i = 0; i < rt->function_count; i++)
        if (!bit_test(m.functions, i)) {
          oti_free_function(rt->functions[i]);
          rt->functions[i] = NULL;
        }
    while (rt->function_count && !rt->functions[rt->function_count - 1]) rt->function_count--;
    while (rt->constant_count && !rt->constant_state[rt->constant_count - 1]) rt->constant_count--;
    rt->constant_roots.count = rt->constant_count;
    if (!oti_reindex_text_constants(rt)) ok = false;
    rt->constant_free = rt->function_free = 0;
  }
  /* The collection also clears the reclaim marks, including those left by
   * a mark that failed partway. */
  oti_heap_collect(&rt->heap);
  /* Collecting makes room for fast allocation, which GC stress does without. */
  if (rt->stress_gc) oti_heap_set_ready(&rt->heap, rt->heap.used);
  if (rt->stack_stale > rt->sp) rt->stack_stale = rt->sp;
  oti_foreign_collect(rt);
  if (m.functions != local_functions) free(m.functions);
  if (m.constants != local_constants) free(m.constants);
  free(m.work);
  return ok;
}
