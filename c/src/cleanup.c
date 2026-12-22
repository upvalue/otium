#include "internal.h"
#include <string.h>

void oti_restore_cleanups(ot_state* rt, size_t count) { rt->cleanup_count = count; }

bool oti_install_cleanup(ot_state* rt, bool outcome) {
  size_t count = rt->cleanup_count;
  if (count >= rt->stack_limit) return oti_error(rt, "cleanup limit exceeded");
  if (!oti_grow(rt, (void**)&rt->cleanup_states, &rt->cleanup_state_capacity, count + 1,
                sizeof(oti_cleanup)) ||
      !oti_grow(rt, (void**)&rt->cleanups, &rt->cleanup_capacity, count + 1, sizeof(ot_value)))
    return false;
  rt->cleanups[count] = rt->stack[rt->sp - 1];
  rt->cleanup_states[count] =
      (oti_cleanup){{rt->frame_count, rt->sp - 1, 0, rt->param_count, rt->handler_count,
                     rt->handler_top, rt->restart_scope_count, count, 0},
                    rt->try_count,
                    outcome};
  oti_restore_cleanups(rt, count + 1);
  return true;
}

/* Drop the saves above count: cleanups that raised never came back for them. */
void oti_drop_unwinds(ot_state* rt, size_t count) {
  while (rt->unwind_count > count) oti_release_error(&rt->unwinds[--rt->unwind_count].error);
}

bool oti_begin_cleanup(ot_state* rt, uintptr_t place, ot_value* outcome) {
  size_t index = rt->cleanup_count - 1;
  oti_cleanup cleanup = rt->cleanup_states[index];
  oti_restore_cleanups(rt, index);
  if (!oti_grow(rt, (void**)&rt->unwinds, &rt->unwind_capacity, rt->unwind_count + 1,
                sizeof(oti_unwind_save)))
    return false;
  oti_unwind_save* u = &rt->unwinds[rt->unwind_count++];
  *u = (oti_unwind_save){place,
                         rt->error,
                         rt->condition_values[0],
                         {rt->restart_transfer[0], rt->restart_transfer[1]},
                         rt->exit_status,
                         rt->raised,
                         rt->signaled,
                         rt->restart_pending,
                         rt->exit_pending,
                         rt->interrupted};
  rt->error = (oti_error_record){.slots = {OT_NIL, OT_NIL, OT_NIL, OT_NIL}};
  bool error = !u->restart && !u->exiting && !u->interrupted;
  rt->frame_count = cleanup.state.frames;
  rt->try_count = cleanup.tries;
  rt->sp = cleanup.state.sp;
  oti_restore_params(rt, cleanup.state.params);
  oti_restore_handlers(rt, cleanup.state.handlers, cleanup.state.handler_top);
  oti_restore_restarts(rt, cleanup.state.restarts);
  rt->raised = rt->signaled = rt->restart_pending = rt->exit_pending = rt->interrupted = false;
  rt->condition_values[0] = OT_NIL;
  rt->restart_transfer[0] = rt->restart_transfer[1] = OT_NIL;
  *outcome = OT_NIL;
  if (error) {
    /* The cleanup sees the condition, and unwinding goes on raising it. */
    ot_value condition = u->raised ? u->condition : oti_condition_of(rt, &u->error);
    u = &rt->unwinds[rt->unwind_count - 1];
    if (!condition) {
      oti_drop_unwinds(rt, rt->unwind_count - 1);
      return false;
    }
    u->condition = *outcome = condition;
    u->raised = true;
  } else if (u->exiting || u->interrupted) {
    *outcome = oti_intern(rt, K_KEYWORD, ":quit", 5);
    if (!*outcome) return false;
  }
  return true;
}

void oti_end_cleanup(ot_state* rt) {
  oti_unwind_save u = rt->unwinds[--rt->unwind_count];
  oti_clear_error(rt);
  rt->error = u.error;
  rt->raised = u.raised;
  rt->signaled = u.signaled;
  rt->condition_values[0] = u.condition;
  rt->restart_pending = u.restart;
  rt->restart_transfer[0] = u.transfer[0];
  rt->restart_transfer[1] = u.transfer[1];
  rt->interrupted = u.interrupted;
  rt->exit_pending = u.exiting;
  rt->exit_status = u.status;
}
