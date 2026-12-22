#include "internal.h"
#include <string.h>

void oti_restore_cleanups(ot_state* rt, size_t count) { rt->cleanup_count = count; }

void oti_clear_pending(ot_state* rt) {
  oti_clear_error(rt);
  rt->raised = rt->signaled = rt->restart_pending = rt->exit_pending = rt->interrupted = false;
  rt->condition_values[0] = OT_NIL;
  rt->restart_transfer[0] = rt->restart_transfer[1] = OT_NIL;
}

void oti_take_pending(ot_state* rt, oti_pending* p) {
  *p = (oti_pending){rt->error,
                     rt->condition_values[0],
                     {rt->restart_transfer[0], rt->restart_transfer[1]},
                     rt->exit_status,
                     rt->raised,
                     rt->signaled,
                     rt->restart_pending,
                     rt->exit_pending,
                     rt->interrupted};
  rt->error = (oti_error_record){.slots = {OT_NIL, OT_NIL, OT_NIL, OT_NIL}};
  oti_clear_pending(rt);
}

void oti_restore_pending(ot_state* rt, const oti_pending* p) {
  oti_clear_error(rt);
  rt->error = p->error;
  rt->condition_values[0] = p->condition;
  rt->restart_transfer[0] = p->transfer[0];
  rt->restart_transfer[1] = p->transfer[1];
  rt->exit_status = p->status;
  rt->raised = p->raised;
  rt->signaled = p->signaled;
  rt->restart_pending = p->restart;
  rt->exit_pending = p->exiting;
  rt->interrupted = p->interrupted;
}

void oti_root_pending(ot_state* rt, oti_pending* p, oti_roots roots[2]) {
  oti_roots_push(&rt->heap, &roots[0], p->error.slots, 4);
  oti_roots_push(&rt->heap, &roots[1], &p->condition, 3);
}

_Static_assert(offsetof(oti_pending, transfer) ==
                   offsetof(oti_pending, condition) + sizeof(ot_value),
               "a pending condition and transfer are rooted together");

oti_try_frame oti_mark(ot_state* rt, size_t target, size_t slot) {
  return (oti_try_frame){rt->frame_count,
                         rt->sp,
                         target,
                         rt->param_count,
                         rt->handler_count,
                         rt->handler_top,
                         rt->restart_scope_count,
                         rt->cleanup_count,
                         slot};
}

void oti_return_to(ot_state* rt, const oti_try_frame* mark) {
  oti_restore_params(rt, mark->params);
  oti_restore_handlers(rt, mark->handlers, mark->handler_top);
  oti_restore_restarts(rt, mark->restarts);
  rt->sp = mark->sp;
}

bool oti_install_cleanup(ot_state* rt, bool outcome) {
  size_t count = rt->cleanup_count;
  if (count >= rt->stack_limit) return oti_error(rt, "cleanup limit exceeded");
  if (!oti_grow(rt, (void**)&rt->cleanup_states, &rt->cleanup_state_capacity, count + 1,
                sizeof(oti_cleanup)) ||
      !oti_grow(rt, (void**)&rt->cleanups, &rt->cleanup_capacity, count + 1, sizeof(ot_value)))
    return false;
  rt->cleanups[count] = rt->stack[rt->sp - 1];
  rt->sp--;
  rt->cleanup_states[count] = (oti_cleanup){oti_mark(rt, 0, 0), rt->try_count, outcome};
  rt->sp++;
  oti_restore_cleanups(rt, count + 1);
  return true;
}

/* Drop the saves above count: cleanups that raised never came back for them. */
void oti_drop_unwinds(ot_state* rt, size_t count) {
  while (rt->unwind_count > count)
    oti_release_error(&rt->unwinds[--rt->unwind_count].pending.error);
}

bool oti_begin_cleanup(ot_state* rt, uintptr_t place, ot_value* outcome) {
  size_t index = rt->cleanup_count - 1;
  oti_cleanup cleanup = rt->cleanup_states[index];
  oti_restore_cleanups(rt, index);
  if (!oti_grow(rt, (void**)&rt->unwinds, &rt->unwind_capacity, rt->unwind_count + 1,
                sizeof(oti_unwind_save)))
    return false;
  oti_unwind_save* u = &rt->unwinds[rt->unwind_count++];
  u->place = place;
  oti_take_pending(rt, &u->pending);
  oti_pending* p = &u->pending;
  bool error = !p->restart && !p->exiting && !p->interrupted;
  rt->frame_count = cleanup.state.frames;
  rt->try_count = cleanup.tries;
  oti_return_to(rt, &cleanup.state);
  *outcome = OT_NIL;
  if (error) {
    /* The cleanup sees the condition, and unwinding goes on raising it. */
    ot_value condition = p->raised ? p->condition : oti_condition_of(rt, &p->error);
    p = &rt->unwinds[rt->unwind_count - 1].pending;
    if (!condition) {
      oti_drop_unwinds(rt, rt->unwind_count - 1);
      return false;
    }
    p->condition = *outcome = condition;
    p->raised = true;
  } else if (p->exiting || p->interrupted) {
    *outcome = oti_intern(rt, K_KEYWORD, ":quit", 5);
    if (!*outcome) return false;
  }
  return true;
}

void oti_end_cleanup(ot_state* rt) {
  oti_restore_pending(rt, &rt->unwinds[--rt->unwind_count].pending);
}
