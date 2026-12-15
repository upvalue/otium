#include "internal.h"

/* Green threads: many threads of Otium code on one native thread.
 *
 * Native code runs on Otium stacks, one per thread, and all C runs on the
 * one C stack (native.c). A thread is switched only when it has no C frames
 * of its own: when a builtin it called parks, at a poll, or when it
 * finishes, and never while C is waiting on Otium code it called. So a
 * thread that isn't running is its saved exec block, its Otium stack and
 * where to continue: the start of the thread, the C call it was preempted
 * in, or the builtin call that parked, which is dispatched again when the
 * thread wakes. Waiting builtins are written for that: they mark the thread
 * waiting and return OTI_PARKED, and when called again they see the wake
 * value (retried) and return it or check again.
 *
 * The scheduler runs on the C stack: it saves the running thread's exec,
 * loads the next one's, raises in it whatever is pending (^C on the main
 * thread, a kill, an exit, a deadlock), runs an interrupt thunk, and jumps
 * into it with oti_native_resume.
 *
 * The run queue is FIFO, timers are sorted by deadline, and a waiting
 * thread is on at most one wait queue and the timer list; waking takes it
 * off both, so a timeout and a wake can't both happen. Preemption is a
 * ticker that trips the poll limit every millisecond; the runtime checks
 * its queues and deadlines before yielding. With
 * OTIUM_SCHED=seed[:slice] the scheduler is deterministic instead, for
 * tests: every poll counts towards a slice of that many polls (random from
 * the seed when not given), the next thread is chosen at random, and time
 * is virtual, jumping to the next deadline when nothing can run. */

#ifdef OTIUM_NATIVE

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

typedef enum { T_RUNNABLE, T_RUNNING, T_WAITING, T_DONE, T_FAILED, T_KILLED } oti_thread_state;

/* How a thread that isn't running continues. */
typedef enum { R_BEGIN, R_REDISPATCH, R_RETURN } oti_resume;

typedef struct oti_thread oti_thread;

typedef struct oti_interruption {
  struct oti_interruption* previous;
  oti_exec exec;
  oti_resume resume;
  ot_value entry, args, wake_value;
  size_t saved_atomic, cursor;
  bool woken;
} oti_interruption;

/* A wait queue: threads parked until something wakes them. poll_round and
 * poll_slot mark where poll_fds put its fd in this round. */
typedef struct {
  oti_thread *head, *tail;
  uint64_t poll_round;
  size_t poll_slot;
} oti_waitq;

struct oti_thread {
  /* Saved while another thread runs. */
  oti_exec exec;
  oti_interruption* interruptions;
  oti_resume resume;
  ot_value object, entry, args, wake_value, kill_reason;
  ot_value watchdog;
  /* Thunks thread/interrupt! and watchdogs queued for this thread, run one
   * at a time in order: the next starts once the one before has finished. */
  ot_value* interrupts;
  size_t interrupt_count, interrupt_capacity;
  uint64_t watchdog_at;
  /* Monitors: (watcher . ref) pairs to send an exit message when it ends. */
  ot_value watchers;
  oti_thread_state state;
  /* Links on the run queue or the wait queue it is parked on. */
  oti_thread *next, *prev;
  oti_waitq* queue;
  /* Where it is in the timer heap while timed, and the order it was added
   * in, which breaks ties between equal deadlines. */
  size_t timer_index;
  uint64_t timer_order;
  /* The wait queue object queue is part of, kept alive while this thread is
   * parked on it, or nil for a queue in a thread record. */
  ot_value queue_object;
  uint64_t deadline;
  /* woken: the parked builtin call is being dispatched again. */
  bool timed, daemon, kill_pending, mail_waiting, woken;
  /* The atomic depth %park released for its wait. */
  size_t saved_atomic;
  /* Messages are mailbox_count fields of the K_ARRAY_DATA mailbox (or nil)
   * from mailbox_head. cursor is where receive's scan is, counted from the
   * first message. */
  ot_value mailbox;
  size_t mailbox_head, mailbox_count, cursor;
  oti_waitq joiners;
  /* The fds %wait-fds parked on; fd_waiting while it is parked. */
  struct pollfd* fds;
  size_t fd_count, fd_capacity;
  bool fd_waiting;
};

struct oti_threads {
  /* Live threads, including the running one. */
  oti_thread** all;
  size_t count, capacity;
  /* NULL while a finished thread hands over to the next. */
  oti_thread *current, *primordial;
  oti_waitq run;
  /* A binary heap of timed threads, earliest deadline first. */
  oti_thread** timers;
  size_t timer_count, timer_capacity;
  uint64_t timer_order;
  /* Descriptor waits from ports and %wait-fds, rebuilt at each switch.
   * Entries sharing a port queue are coalesced before polling. */
  size_t fd_waiters;
  struct pollfd* polled;
  oti_thread** polled_threads;
  size_t polled_capacity;
  uint64_t poll_round;
  int poll_error;
  /* When fds were last polled, in real time: with runnable threads they are
   * polled at most once a millisecond, not at every switch. */
  uint64_t last_poll;
  /* Whether any thread may have a watchdog deadline, to skip the scan. */
  bool watchdogs;
  /* Keywords the scheduler compares and returns, interned once at setup. */
  ot_value deadlock, timeout;
  _Atomic sig_atomic_t preempt;
  pthread_t ticker;
  _Atomic bool stop;
  bool ticking;
  /* The deterministic test scheduler. */
  bool test;
  uint64_t seed, slice, budget, now;
};

typedef struct {
  oti_object_header header;
  ot_value name, result, status;
  /* NULL once the thread has finished. */
  oti_thread* thread;
} oti_thread_obj;

OTI_LAYOUT(oti_thread_obj, 3, thread);

/* The queue is part of the object, which is pinned, so a parked thread's
 * queue pointer stays good; the thread's queue_object keeps it alive. */
typedef struct {
  oti_object_header header;
  oti_waitq queue;
} oti_waitq_obj;

OTI_LAYOUT(oti_waitq_obj, 0, queue);

/* --- Time ----------------------------------------------------------------- */

static uint64_t now(const oti_threads* ts) {
  if (ts && ts->test) return ts->now;
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

static void pause_for(uint64_t ns) {
  struct timespec pause = {(time_t)(ns / 1000000000u), (long)(ns % 1000000000u)};
  nanosleep(&pause, NULL);
}

/* A deadline seconds from now, or 0 for none (nil or #f). now() is never 0,
 * so zero seconds is a deadline that has already passed: the wait doesn't
 * park. */
static bool deadline_after(ot_state* rt, const char* who, ot_value seconds, uint64_t* deadline) {
  double s;
  if (seconds == OT_NIL || seconds == OT_FALSE) {
    *deadline = 0;
    return true;
  }
  if (!oti_number(rt, who, seconds, &s)) return false;
  if (s != s) return oti_type_error(rt, who, "a number of seconds", seconds);
  if (s < 0) s = 0;
  if (s > 1e9) s = 1e9;
  /* Round up, so a wait never ends before it was asked to. Rounding to the
   * nearest could put a deadline just short of a time computed from the
   * clock; a waiter woken there finds it not yet due, asks for less than a
   * nanosecond, and polls forever under the test scheduler, whose clock only
   * moves when threads park. Zero seconds stays a deadline already passed. */
  double ns = s * 1e9;
  uint64_t whole = (uint64_t)ns;
  *deadline = now(rt->threads) + whole + ((double)whole < ns ? 1 : 0);
  return true;
}

/* A deadline %thread-deadline made, or nil for none. Waiting builtins take
 * absolute deadlines, since a parked call is dispatched again. */
static bool deadline_arg(ot_state* rt, const char* who, ot_value v, uint64_t* deadline) {
  if (v == OT_NIL || v == OT_FALSE) {
    *deadline = 0;
    return true;
  }
  if (!ot_is_int(v) || ot_to_int(v) <= 0)
    return oti_type_error(rt, who, "a deadline from %thread-deadline", v);
  *deadline = (uint64_t)ot_to_int(v);
  return true;
}

/* --- Queues -------------------------------------------------------------- */

static void enqueue(oti_waitq* q, oti_thread* t) {
  t->next = NULL;
  t->prev = q->tail;
  if (q->tail) q->tail->next = t;
  else q->head = t;
  q->tail = t;
}

static void unlink_from(oti_waitq* q, oti_thread* t) {
  if (t->prev) t->prev->next = t->next;
  else q->head = t->next;
  if (t->next) t->next->prev = t->prev;
  else q->tail = t->prev;
  t->next = t->prev = NULL;
}

static oti_thread* dequeue(oti_waitq* q) {
  oti_thread* t = q->head;
  if (t) unlink_from(q, t);
  return t;
}

static size_t queue_length(const oti_waitq* q) {
  size_t n = 0;
  for (const oti_thread* t = q->head; t; t = t->next) n++;
  return n;
}

static bool timer_before(const oti_thread* a, const oti_thread* b) {
  return a->deadline < b->deadline ||
         (a->deadline == b->deadline && a->timer_order < b->timer_order);
}

static void timer_place(oti_threads* ts, size_t i, oti_thread* t) {
  ts->timers[i] = t;
  t->timer_index = i;
}

/* Move t, at i, up or down the heap to where it belongs. */
static void timer_settle(oti_threads* ts, size_t i, oti_thread* t) {
  while (i && timer_before(t, ts->timers[(i - 1) / 2])) {
    timer_place(ts, i, ts->timers[(i - 1) / 2]);
    i = (i - 1) / 2;
  }
  for (;;) {
    size_t child = 2 * i + 1;
    if (child >= ts->timer_count) break;
    if (child + 1 < ts->timer_count && timer_before(ts->timers[child + 1], ts->timers[child]))
      child++;
    if (!timer_before(ts->timers[child], t)) break;
    timer_place(ts, i, ts->timers[child]);
    i = child;
  }
  timer_place(ts, i, t);
}

static bool add_timer(ot_state* rt, oti_thread* t) {
  oti_threads* ts = rt->threads;
  if (!oti_grow(rt, (void**)&ts->timers, &ts->timer_capacity, ts->timer_count + 1,
                sizeof(oti_thread*)))
    return false;
  t->timer_order = ts->timer_order++;
  timer_settle(ts, ts->timer_count++, t);
  t->timed = true;
  return true;
}

static void remove_timer(oti_threads* ts, oti_thread* t) {
  if (!t->timed) return;
  oti_thread* last = ts->timers[--ts->timer_count];
  if (last != t) timer_settle(ts, t->timer_index, last);
  t->timed = false;
}

/* Make a parked thread runnable, its wait ending with value. */
static void wake(ot_state* rt, oti_thread* t, ot_value value) {
  oti_threads* ts = rt->threads;
  if (t->state != T_WAITING) return;
  if (t->queue) {
    unlink_from(t->queue, t);
    t->queue = NULL;
    t->queue_object = OT_NIL;
  }
  remove_timer(ts, t);
  if (t->fd_waiting) {
    t->fd_waiting = false;
    ts->fd_waiters--;
  }
  t->mail_waiting = false;
  t->wake_value = value;
  t->state = T_RUNNABLE;
  enqueue(&ts->run, t);
}

/* --- Thread objects and the registry -------------------------------------- */

static oti_thread_obj* as_thread(ot_value v) { return OTI_CAST(oti_thread_obj, K_THREAD, v); }

static ot_value keyword(ot_state* rt, const char* name) {
  return oti_intern(rt, K_KEYWORD, name, strlen(name));
}

static const char* state_name(oti_thread_state s) {
  switch (s) {
    case T_RUNNABLE:
    case T_RUNNING: return ":runnable";
    case T_WAITING: return ":waiting";
    case T_DONE: return ":done";
    case T_FAILED: return ":failed";
    case T_KILLED: return ":killed";
  }
  return ":killed";
}

static void visit_thread(ot_state* rt, oti_thread* t, oti_root_visitor visit, void* context) {
  visit(context, &t->object);
  visit(context, &t->entry);
  visit(context, &t->args);
  visit(context, &t->wake_value);
  visit(context, &t->kill_reason);
  visit(context, &t->queue_object);
  visit(context, &t->watchdog);
  for (size_t i = 0; i < t->interrupt_count; i++) visit(context, &t->interrupts[i]);
  visit(context, &t->watchers);
  for (oti_interruption* i = t->interruptions; i; i = i->previous) {
    oti_visit_exec(rt, &i->exec, visit, context);
    visit(context, &i->entry);
    visit(context, &i->args);
    visit(context, &i->wake_value);
  }
  visit(context, &t->mailbox);
  if (t != rt->threads->current && t->state < T_DONE) oti_visit_exec(rt, &t->exec, visit, context);
}

void oti_visit_threads(ot_state* rt, oti_root_visitor visit, void* context) {
  oti_threads* ts = rt->threads;
  if (!ts) return;
  visit(context, &ts->deadlock);
  visit(context, &ts->timeout);
  for (size_t i = 0; i < ts->count; i++) visit_thread(rt, ts->all[i], visit, context);
}

static void free_thread(oti_thread* t) {
  free(t->interrupts);
  free(t->fds);
  free(t);
}

static void unregister(oti_threads* ts, oti_thread* t) {
  for (size_t i = 0; i < ts->count; i++)
    if (ts->all[i] == t) {
      ts->all[i] = ts->all[--ts->count];
      return;
    }
}

/* --- Mailboxes ----------------------------------------------------------- */

static ot_value* mail(oti_thread* t) {
  return oti_as_array_data(t->mailbox)->items + t->mailbox_head;
}

static size_t mailbox_capacity(const oti_thread* t) {
  return t->mailbox == OT_NIL ? 0 : ((oti_object_header*)t->mailbox)->fields;
}

/* Append *message, which must be rooted, to t's mailbox. Room at the end
 * comes from moving the messages to the front when they start past
 * halfway, else from a mailbox twice the size. */
static bool mailbox_push(ot_state* rt, oti_thread* t, const ot_value* message) {
  size_t capacity = mailbox_capacity(t), head = t->mailbox_head, n = t->mailbox_count;
  if (head + n == capacity) {
    ot_value* items = capacity ? oti_as_array_data(t->mailbox)->items : NULL;
    if (head && head >= capacity / 2) {
      memmove(items, items + head, n * sizeof(ot_value));
      for (size_t i = n; i < head + n; i++) items[i] = OT_NIL;
    } else {
      if (capacity >= UINT32_MAX / 2) return oti_error(rt, "mailbox too large");
      size_t grown = capacity < 8 ? 8 : capacity * 2;
      /* t->mailbox is a root while t is live, so it is current after this. */
      ot_value storage = oti_alloc(rt, K_ARRAY_DATA, (uint32_t)grown, 0);
      if (!storage) return false;
      if (n) memcpy(oti_as_array_data(storage)->items, mail(t), n * sizeof(ot_value));
      t->mailbox = storage;
    }
    t->mailbox_head = 0;
  }
  mail(t)[t->mailbox_count++] = *message;
  return true;
}

/* Remove the message at, counted from the first, moving whichever side of
 * it is shorter: taking the first message is constant time. Messages after
 * it are counted one less. */
static void mailbox_remove(oti_thread* t, size_t at) {
  ot_value* items = mail(t);
  size_t n = t->mailbox_count;
  if (at < n / 2) {
    memmove(items + 1, items, at * sizeof(ot_value));
    items[0] = OT_NIL;
    t->mailbox_head++;
  } else {
    memmove(items + at, items + at + 1, (n - at - 1) * sizeof(ot_value));
    items[n - 1] = OT_NIL;
  }
  if (!--t->mailbox_count) t->mailbox_head = 0;
}

/* --- Preemption ---------------------------------------------------------- */

/* The ticker trips the poll limit every millisecond. Only the runtime
 * thread reads scheduler queues; the pthread touches atomic words only. */
static void* ticker(void* data) {
  ot_state* rt = data;
  oti_threads* ts = rt->threads;
  while (!ts->stop) {
    pause_for(1000000);
    ts->preempt = 1;
    __atomic_store_n(&rt->poll_limit, UINTPTR_MAX, __ATOMIC_RELAXED);
  }
  return NULL;
}

static bool start_ticker(ot_state* rt) {
  oti_threads* ts = rt->threads;
  if (ts->test || ts->ticking) return true;
  sigset_t all, previous;
  sigfillset(&all);
  int error = pthread_sigmask(SIG_BLOCK, &all, &previous);
  if (error) return oti_error(rt, "cannot block ticker signals");
  error = pthread_create(&ts->ticker, NULL, ticker, rt);
  pthread_sigmask(SIG_SETMASK, &previous, NULL);
  if (error) return oti_error(rt, "cannot start thread ticker");
  ts->ticking = true;
  return true;
}

static uint64_t next_random(oti_threads* ts) {
  /* xorshift64* */
  uint64_t x = ts->seed;
  x ^= x >> 12;
  x ^= x << 25;
  x ^= x >> 27;
  ts->seed = x;
  return x * 2685821657736338717u;
}

static void new_slice(oti_threads* ts) {
  if (ts->test) ts->budget = ts->slice ? ts->slice : 1 + next_random(ts) % 50;
}

/* The scheduler and the primordial thread's record, made on first use, so a
 * program without threads has none of this. The ticker starts with the
 * first spawn. */
static bool setup(ot_state* rt) {
  if (rt->threads) return true;
  if (!rt->native_mode) return oti_error(rt, "threads need native code (run without --c.vm)");
  oti_threads* ts = calloc(1, sizeof(*ts));
  oti_thread* primordial = calloc(1, sizeof(*primordial));
  if (!ts || !primordial) {
    free(ts);
    free(primordial);
    return oti_error(rt, "out of host memory");
  }
  ts->all = malloc(8 * sizeof(oti_thread*));
  if (!ts->all) {
    free(ts);
    free(primordial);
    return oti_error(rt, "out of host memory");
  }
  ts->capacity = 8;
  ts->deadlock = ts->timeout = OT_NIL;
  rt->threads = ts;
  primordial->object = primordial->entry = primordial->args = OT_NIL;
  primordial->wake_value = primordial->kill_reason = OT_NIL;
  primordial->watchdog = primordial->queue_object = primordial->mailbox = OT_NIL;
  primordial->watchers = OT_EMPTY;
  primordial->state = T_RUNNING;
  ts->primordial = ts->current = primordial;
  ts->all[ts->count++] = primordial;
  const char* sched = getenv("OTIUM_SCHED");
  if (sched && *sched) {
    ts->test = true;
    char* end;
    ts->seed = strtoull(sched, &end, 10) * 2654435761u + 88172645463325252u;
    ts->slice = *end == ':' ? strtoull(end + 1, NULL, 10) : 0;
    ts->now = 1;
    new_slice(ts);
    __atomic_store_n(&rt->poll_limit, UINTPTR_MAX, __ATOMIC_RELAXED);
  }
  ot_value object = oti_alloc(rt, K_THREAD, 3, OTI_BYTES(oti_thread_obj, 3));
  if (!object) return false;
  as_thread(object)->name = OT_NIL;
  as_thread(object)->result = as_thread(object)->status = OT_NIL;
  as_thread(object)->thread = primordial;
  primordial->object = object;
  ot_value name = keyword(rt, ":main");
  if (!name) return false;
  as_thread(primordial->object)->name = name;
  if (!(ts->deadlock = keyword(rt, ":deadlock")) || !(ts->timeout = keyword(rt, ":timeout")))
    return false;
  return true;
}

void oti_threads_destroy(ot_state* rt) {
  oti_threads* ts = rt->threads;
  if (!ts) return;
  ts->stop = true;
  if (ts->ticking) pthread_join(ts->ticker, NULL);
  /* The running thread's exec is rt->exec, which the runtime frees. */
  for (size_t i = 0; i < ts->count; i++) {
    oti_thread* t = ts->all[i];
    if (t != ts->current) oti_exec_free(rt, &t->exec);
    while (t->interruptions) {
      oti_interruption* previous = t->interruptions->previous;
      oti_exec_free(rt, &t->interruptions->exec);
      free(t->interruptions);
      t->interruptions = previous;
    }
    free_thread(t);
  }
  free(ts->all);
  free(ts->timers);
  free(ts->polled);
  free(ts->polled_threads);
  free(ts);
  rt->threads = NULL;
}

size_t oti_thread_count(ot_state* rt) { return rt->threads ? rt->threads->count : 1; }

static bool grow_exec_args(ot_state* rt, oti_native_exec* n, size_t capacity) {
  if (n->args_capacity >= capacity) return true;
  size_t old = n->args_capacity;
  if (!oti_grow(rt, (void**)&n->args, &n->args_capacity, capacity, sizeof(ot_value))) return false;
  for (size_t j = old; j < n->args_capacity; j++) n->args[j] = OT_NIL;
  return true;
}

bool oti_threads_grow_args(ot_state* rt) {
  oti_threads* ts = rt->threads;
  if (!ts) return true;
  size_t capacity = rt->native.args_capacity;
  for (size_t i = 0; i < ts->count; i++) {
    oti_thread* t = ts->all[i];
    if (t != ts->current && !grow_exec_args(rt, &t->exec.native, capacity)) return false;
    for (oti_interruption* saved = t->interruptions; saved; saved = saved->previous)
      if (!grow_exec_args(rt, &saved->exec.native, capacity)) return false;
  }
  return true;
}

/* --- Switching ------------------------------------------------------------ */

/* Whether the running thread can be switched out: native code is running
 * and C isn't waiting on Otium code it called. */
static bool can_switch(ot_state* rt) {
  return rt->native_c_base && rt->native_c_sp == rt->native_c_base;
}

static bool loading_module(ot_state* rt) { return oti_module_depth(rt) > 0; }

/* Queue thunk to run on t at its next safe point. */
static bool push_interrupt(ot_state* rt, oti_thread* t, ot_value thunk) {
  if (!oti_grow(rt, (void**)&t->interrupts, &t->interrupt_capacity, t->interrupt_count + 1,
                sizeof(ot_value)))
    return false;
  t->interrupts[t->interrupt_count++] = thunk;
  return true;
}

/* Whether t has a queued interrupt it can start: none is running. */
static bool interrupt_ready(const oti_thread* t) { return t->interrupt_count && !t->interruptions; }

/* Wake threads whose deadline has passed, with :timeout. */
static void expire(ot_state* rt) {
  oti_threads* ts = rt->threads;
  if (ts->watchdogs) {
    uint64_t real = now(NULL);
    bool pending = false;
    for (size_t i = 0; i < ts->count; i++) {
      oti_thread* thread = ts->all[i];
      if (thread->watchdog_at && real >= thread->watchdog_at) {
        thread->watchdog_at = 0;
        /* Out of host memory, the watchdog is lost; nothing better to do. */
        if (push_interrupt(rt, thread, thread->watchdog)) wake(rt, thread, OT_NIL);
        else oti_clear_error(rt);
      }
      pending |= thread->watchdog_at != 0;
    }
    ts->watchdogs = pending;
  }
  if (!ts->timer_count || ts->timers[0]->deadline > now(ts)) return;
  ot_value timeout = rt->threads->timeout;
  uint64_t t = now(ts);
  while (ts->timer_count && ts->timers[0]->deadline <= t) wake(rt, ts->timers[0], timeout);
}

/* Wake threads whose fds are ready, waiting up to timeout_ms (-1 for no
 * limit) for one to be. They see what is ready when %wait-fds runs again. */
static void poll_fds(ot_state* rt, int timeout_ms) {
  oti_threads* ts = rt->threads;
  if (!timeout_ms && !ts->fd_waiters) {
    if (rt->interrupt_flag && *rt->interrupt_flag) wake(rt, ts->primordial, OT_NIL);
    return;
  }
  size_t n = 1;
  for (size_t i = 0; i < ts->count; i++) {
    oti_thread* t = ts->all[i];
    if (t->fd_waiting) n += t->fd_count;
  }
  if (n > ts->polled_capacity) {
    struct pollfd* fds = realloc(ts->polled, n * sizeof(*fds));
    if (fds) ts->polled = fds;
    oti_thread** owners = realloc(ts->polled_threads, n * sizeof(*owners));
    if (owners) ts->polled_threads = owners;
    if (!fds || !owners) {
      ts->poll_error = ENOMEM;
      wake(rt, ts->primordial, OT_NIL);
      return;
    }
    ts->polled_capacity = n;
  }
  n = 1;
  ts->polled[0] = (struct pollfd){.fd = rt->wake_pipe[0], .events = POLLIN};
  /* Threads parked on one port's queue share its fd's entry. */
  uint64_t round = ++ts->poll_round;
  for (size_t i = 0; i < ts->count; i++) {
    oti_thread* t = ts->all[i];
    if (!t->fd_waiting) continue;
    for (size_t j = 0; j < t->fd_count; j++) {
      oti_waitq* q = t->queue;
      size_t k = q && q->poll_round == round ? q->poll_slot : n;
      if (k < n && ts->polled[k].fd == t->fds[j].fd) ts->polled[k].events |= t->fds[j].events;
      else {
        if (q && q->poll_round != round) {
          q->poll_round = round;
          q->poll_slot = n;
        }
        ts->polled[n] = t->fds[j];
        ts->polled_threads[n++] = t;
      }
    }
  }
  if (rt->interrupt_flag && *rt->interrupt_flag) timeout_ms = 0;
  int ready = poll(ts->polled, (nfds_t)n, timeout_ms);
  ts->last_poll = now(NULL);
  if (ts->polled[0].revents) oti_drain_wake(rt);
  if (rt->interrupt_flag && *rt->interrupt_flag) wake(rt, ts->primordial, OT_NIL);
  if (ready < 0 && errno != EINTR) {
    ts->poll_error = errno;
    wake(rt, ts->primordial, OT_NIL);
  }
  if (ready <= 0) return;
  for (size_t i = 1; i < n; i++) {
    if (!ts->polled[i].revents) continue;
    oti_thread* t = ts->polled_threads[i];
    oti_waitq* q = t->queue;
    if (q) {
      while (q->head) wake(rt, q->head, OT_TRUE);
    } else wake(rt, t, OT_TRUE);
  }
}

/* How long the idle scheduler may wait in poll(), in milliseconds: until the
 * next deadline, or -1 for as long as it takes. */
static int idle_timeout(oti_threads* ts) {
  uint64_t delay = UINT64_MAX, t = now(ts);
  if (ts->timer_count) {
    uint64_t deadline = ts->timers[0]->deadline;
    delay = deadline > t ? deadline - t : 0;
  }
  t = now(NULL);
  for (size_t i = 0; ts->watchdogs && i < ts->count; i++) {
    uint64_t deadline = ts->all[i]->watchdog_at;
    if (deadline) {
      uint64_t left = deadline > t ? deadline - t : 0;
      if (left < delay) delay = left;
    }
  }
  if (delay == UINT64_MAX) return -1;
  uint64_t ms = (delay + 999999u) / 1000000u;
  return ms > INT32_MAX ? INT32_MAX : (int)ms;
}

static oti_thread* pick(oti_threads* ts) {
  if (!ts->test || !ts->run.head) return dequeue(&ts->run);
  size_t k = (size_t)(next_random(ts) % queue_length(&ts->run));
  oti_thread* t = ts->run.head;
  while (k--) t = t->next;
  unlink_from(&ts->run, t);
  return t;
}

/* What a thread checks as it continues after a wait or a preemption. False
 * when it must unwind instead: ^C on the main thread, an interrupt thunk
 * that failed, a kill, another thread's exit, or a deadlock. */
static bool checks(ot_state* rt, oti_thread* t) {
  oti_threads* ts = rt->threads;
  if (t == ts->primordial && ts->poll_error) {
    int error = ts->poll_error;
    ts->poll_error = 0;
    return oti_errorf(rt, "scheduler poll: %s", strerror(error));
  }
  if (t == ts->primordial && !oti_interrupt_point(rt)) return false;
  if (t->kill_pending && !rt->interrupted) {
    t->kill_pending = false;
    rt->interrupted = true;
    return oti_error(rt, "thread killed");
  }
  if (rt->exit_pending && t == ts->primordial) {
    if (!oti_failed(rt)) oti_error(rt, "exit requested");
    return false;
  }
  if (t->resume == R_REDISPATCH && t->wake_value == rt->threads->deadlock)
    return oti_coded_error(rt, "E0503", "deadlock: no thread can run and none is sleeping");
  return true;
}

static _Noreturn void finish(ot_state* rt, ot_value result);

/* An interrupt has its own native stack but retains the thread identity.
 * Saving execution state instead of a C continuation lets the thunk park;
 * completion restores the interrupted call, and failure unwinds it. */
/* Fill x, zeroed and with its own native stack, as a fresh execution state
 * with the current one's parameter bindings and namespace, and nothing else.
 * false after recording an error; the caller frees x. */
static bool exec_init(ot_state* rt, oti_exec* x) {
  x->native.callee = x->condition_values[0] = x->pending_output = OT_NIL;
  x->restart_transfer[0] = x->restart_transfer[1] = OT_NIL;
  for (size_t i = 0; i < 4; i++) x->error.slots[i] = OT_NIL;
  x->current_namespace = rt->current_namespace;
  x->required_namespace = UINT32_MAX;
  x->source = OTI_NO_SOURCE;
  /* As much room for arguments as every other thread has. */
  size_t capacity = rt->native.args_capacity;
  x->native.args = malloc(capacity * sizeof(ot_value));
  x->params = rt->param_count ? malloc(2 * rt->param_count * sizeof(ot_value)) : NULL;
  if (!x->native.args || (rt->param_count && !x->params))
    return oti_error(rt, "out of host memory");
  for (size_t i = 0; i < capacity; i++) x->native.args[i] = OT_NIL;
  x->native.args_capacity = capacity;
  if (rt->param_count) memcpy(x->params, rt->params, 2 * rt->param_count * sizeof(ot_value));
  x->param_count = x->param_capacity = rt->param_count;
  return true;
}

static bool start_interruption(ot_state* rt, oti_thread* t) {
  oti_interruption* saved = calloc(1, sizeof(*saved));
  oti_exec fresh = {0};
  if (!saved) return oti_error(rt, "out of host memory");
  if (!oti_native_stack_new(rt, &fresh.native)) {
    free(saved);
    return false;
  }
  if (!exec_init(rt, &fresh)) {
    oti_exec_free(rt, &fresh);
    free(saved);
    return false;
  }
  saved->exec = rt->exec;
  saved->resume = t->resume;
  saved->entry = t->entry;
  saved->args = t->args;
  saved->wake_value = t->wake_value;
  saved->saved_atomic = t->saved_atomic;
  saved->cursor = t->cursor;
  t->cursor = 0;
  saved->woken = t->woken;
  saved->previous = t->interruptions;
  t->interruptions = saved;
  t->entry = t->interrupts[0];
  t->args = OT_EMPTY;
  memmove(t->interrupts, t->interrupts + 1, --t->interrupt_count * sizeof(ot_value));
  t->resume = R_BEGIN;
  t->woken = false;
  rt->exec = fresh;
  __atomic_store_n(&rt->poll_limit, UINTPTR_MAX, __ATOMIC_RELAXED);
  return true;
}

/* Continue t, whose exec is now rt->exec. */
static _Noreturn void enter(ot_state* rt, oti_thread* t) {
  if (interrupt_ready(t) && !rt->atomic && !t->kill_pending && !rt->exit_pending) {
    if (!start_interruption(rt, t)) {
      oti_ports_abandon(rt, t->object);
      if (t->resume == R_BEGIN) finish(rt, 0);
      oti_native_raise(rt);
    }
  }
  if (t->resume == R_BEGIN) {
    if (t->kill_pending) {
      rt->interrupted = true;
      finish(rt, 0);
    }
    size_t argc = 0;
    for (ot_value p = t->args; oti_kind(p, K_PAIR); p = oti_cdr(p)) argc++;
    if (!oti_native_args(rt, argc)) finish(rt, 0);
    size_t i = 0;
    for (ot_value p = t->args; oti_kind(p, K_PAIR); p = oti_cdr(p))
      rt->native.args[i++] = oti_car(p);
    rt->native.callee = t->entry;
    rt->native.argc = argc;
    t->entry = t->args = OT_NIL;
    t->resume = R_RETURN;
    /* As oti_native_invoke counts entries for try and cleanup records. */
    rt->frame_count = 1;
    oti_native_resume(rt, rt->native.stack_top, (uintptr_t)oti_thread_begin,
                      oti_native_entry_of(rt, rt->native.callee));
  }
  /* The checks can run Otium code, whose calls go through native.callee and
   * native.args, so a parked call waits on the value stack meanwhile. */
  size_t base = rt->sp, argc = rt->native.args_live;
  bool parked = t->resume == R_REDISPATCH && oti_stack(rt, base + argc + 1);
  if (parked) {
    rt->stack[base] = rt->native.callee;
    memcpy(rt->stack + base + 1, rt->native.args, argc * sizeof(ot_value));
    rt->sp = base + argc + 1;
    rt->native.args_live = 0;
  }
  bool ok = checks(rt, t);
  if (parked && ok) {
    rt->native.callee = rt->stack[base];
    memcpy(rt->native.args, rt->stack + base + 1, argc * sizeof(ot_value));
    rt->native.argc = rt->native.args_live = argc;
    rt->sp = base;
  }
  if (!ok) {
    /* The parked call is abandoned. */
    oti_ports_abandon(rt, t->object);
    rt->sp = base;
    rt->native.args_live = 0;
    oti_native_raise(rt);
  }
  if (t->resume == R_REDISPATCH) {
    t->woken = true;
    /* Nothing collects between here and dispatch copying them. */
    rt->native.args_live = 0;
    oti_native_resume(rt, rt->native.sp, oti_native_redispatch(rt), 0);
  }
  oti_native_resume(rt, rt->native_c_sp, (uintptr_t)oti_c_resume, OT_NIL);
}

/* Run something else: the running thread has been queued to run again,
 * parked, or (current NULL) finished. Sleeps when only timers can make
 * progress. With nothing runnable and nothing timed, the primordial thread,
 * which is then waiting, wakes with :deadlock. */
static _Noreturn void schedule(ot_state* rt) {
  oti_threads* ts = rt->threads;
  if (ts->current) {
    oti_native_stack_trim(rt, &rt->native);
    ts->current->exec = rt->exec;
  }
  for (;;) {
    expire(rt);
    if (!ts->fd_waiters || !ts->run.head || ts->test || now(NULL) - ts->last_poll >= 1000000u)
      poll_fds(rt, 0);
    oti_thread* next = pick(ts);
    if (next) {
      ts->preempt = 0;
      new_slice(ts);
      next->state = T_RUNNING;
      ts->current = next;
      uintptr_t limit = __atomic_load_n(&rt->poll_limit, __ATOMIC_RELAXED);
      rt->exec = next->exec;
      if (limit != UINTPTR_MAX)
        __atomic_compare_exchange_n(&rt->poll_limit, &limit, rt->native.base_limit, false,
                                    __ATOMIC_RELAXED, __ATOMIC_RELAXED);
      /* Under the test scheduler every poll counts. */
      if (ts->test) __atomic_store_n(&rt->poll_limit, UINTPTR_MAX, __ATOMIC_RELAXED);
      enter(rt, next);
    }
    if (ts->fd_waiters && !(ts->test && ts->timer_count)) {
      /* Under the test scheduler, time jumps to the next deadline instead,
       * having just found nothing ready. */
      poll_fds(rt, idle_timeout(ts));
      continue;
    }
    if (ts->timer_count) {
      uint64_t deadline = ts->timers[0]->deadline, t = now(ts);
      if (ts->test) ts->now = deadline;
      else if (deadline > t) poll_fds(rt, idle_timeout(ts));
      continue;
    }
    if (idle_timeout(ts) >= 0) {
      poll_fds(rt, idle_timeout(ts));
      continue;
    }
    if (ts->primordial->state != T_WAITING) abort();
    wake(rt, ts->primordial, rt->threads->deadlock);
  }
}

_Noreturn void oti_thread_wait(ot_state* rt) {
  rt->threads->current->resume = R_REDISPATCH;
  rt->native.args_live = rt->native.argc;
  schedule(rt);
}

/* Wait until deadline with the whole process, polling for interrupts. False
 * after an interrupt raised. */
static bool block_until(ot_state* rt, uint64_t deadline) {
  for (uint64_t t = now(rt->threads); deadline > t; t = now(rt->threads)) {
    uint64_t step = deadline - t < 10000000u ? deadline - t : 10000000u;
    if (rt->threads && rt->threads->test) rt->threads->now += step;
    else pause_for(step);
    if (!ot_poll_interrupt(rt)) return false;
  }
  return true;
}

/* Park the running thread on q, when given, and until deadline, when not
 * 0. owner is the wait queue object q is part of, or nil. The waiting
 * builtin returns what this returns: OTI_PARKED, 0 when it can't wait
 * here, or :timeout after waiting out the deadline inside atomically. */
static ot_value wait_on(ot_state* rt, oti_waitq* q, ot_value owner, uint64_t deadline) {
  oti_thread* me = rt->threads->current;
  if (!can_switch(rt)) {
    if (loading_module(rt))
      oti_coded_error(rt, "E0502", "cannot wait for another thread while loading a module");
    else oti_coded_error(rt, "E0506", "cannot wait for another thread inside a call from C");
    return 0;
  }
  /* No other thread runs inside atomically, so only the deadline can end
   * this wait: the whole process waits for it. */
  if (rt->atomic) {
    if (!deadline) {
      oti_coded_error(rt, "E0508", "cannot wait for another thread inside atomically");
      return 0;
    }
    return block_until(rt, deadline) ? rt->threads->timeout : 0;
  }
  me->state = T_WAITING;
  me->wake_value = OT_NIL;
  if (q) {
    me->queue = q;
    me->queue_object = owner;
    enqueue(q, me);
  }
  if (deadline) {
    me->deadline = deadline;
    if (!add_timer(rt, me)) {
      if (q) unlink_from(q, me);
      me->queue = NULL;
      me->queue_object = OT_NIL;
      me->state = T_RUNNING;
      return 0;
    }
  }
  return OTI_PARKED;
}

/* Whether this builtin call is a parked one dispatched again, and the value
 * its wait ended with. Every waiting builtin calls this before anything
 * else, so the flag can't outlive the call it belongs to. */
static bool retried(ot_state* rt, ot_value* wake_value) {
  oti_thread* me = rt->threads->current;
  if (!me->woken) return false;
  me->woken = false;
  if (wake_value) *wake_value = me->wake_value;
  return true;
}

/* An interrupt such as ^C is for the main thread. Another thread that finds
 * one pending wakes the main thread, if it is waiting, and yields to it,
 * and the main thread takes the interrupt as it continues. True when the
 * running thread is the main one. */
bool oti_thread_foreground(ot_state* rt) {
  oti_threads* ts = rt->threads;
  if (ts->current == ts->primordial) return true;
  wake(rt, ts->primordial, OT_NIL);
  ts->preempt = 1;
  return false;
}

/* The poll found its limit tripped: yield when the ticker or the test
 * scheduler's slice says so and the thread can be switched. */
bool oti_thread_poll(ot_state* rt) {
  oti_threads* ts = rt->threads;
  if (ts->test) {
    /* Every poll counts; keep the limit tripped so the next one does too. */
    __atomic_store_n(&rt->poll_limit, UINTPTR_MAX, __ATOMIC_RELAXED);
    if (ts->budget && --ts->budget) return true;
    ts->preempt = 1;
  }
  if (!ts->preempt || rt->atomic || !can_switch(rt)) return true;
  ts->preempt = 0;
  if (!ts->run.head && !ts->timer_count && !ts->fd_waiters && !ts->current->watchdog_at &&
      !interrupt_ready(ts->current))
    return true;
  oti_thread* me = ts->current;
  me->state = T_RUNNABLE;
  enqueue(&ts->run, me);
  me->resume = R_RETURN;
  schedule(rt);
}

/* --- Starting and finishing threads -------------------------------------- */

static void notify_watchers(ot_state* rt, ot_value object, ot_value watchers, bool normal);

/* A thread's run ended with result, or 0 after it failed or was killed.
 * Called on the C stack, by oti_thread_end, or by enter for a thread killed
 * before it started. */
_Noreturn void oti_thread_finished(ot_state* rt, ot_value result) { finish(rt, result); }

static _Noreturn void finish(ot_state* rt, ot_value result) {
  oti_threads* ts = rt->threads;
  oti_thread* me = ts->current;
again:
  if (me->interruptions) {
    oti_interruption* saved = me->interruptions;
    bool interrupted = rt->interrupted, signaled = rt->signaled, raised = rt->raised;
    ot_value condition = rt->condition_values[0];
    oti_error_record error = rt->error;
    memset(&rt->error, 0, sizeof(rt->error));
    oti_exec_free(rt, &rt->exec);
    rt->exec = saved->exec;
    me->resume = saved->resume;
    me->entry = saved->entry;
    me->args = saved->args;
    me->wake_value = saved->wake_value;
    me->saved_atomic = saved->saved_atomic;
    me->cursor = saved->cursor;
    me->woken = saved->woken;
    me->interruptions = saved->previous;
    free(saved);
    __atomic_store_n(&rt->poll_limit, UINTPTR_MAX, __ATOMIC_RELAXED);
    if (!result) {
      oti_clear_error(rt);
      rt->error = error;
      rt->interrupted = interrupted;
      rt->signaled = signaled;
      rt->raised = raised;
      rt->condition_values[0] = condition;
      oti_ports_abandon(rt, me->object);
      if (me->resume == R_BEGIN) goto again;
      rt->native.args_live = 0;
      oti_native_raise(rt);
    }
    oti_release_error(&error);
    enter(rt, me);
  }
  rt->frame_count = 0;
  me->entry = me->args = OT_NIL;
  /* The thread stays running until it is done: reporting a failure runs
   * Otium code. */
  oti_thread_state end;
  if (result) {
    end = T_DONE;
    as_thread(me->object)->result = result;
  } else if (rt->interrupted && !rt->exit_pending) {
    end = T_KILLED;
    as_thread(me->object)->result = me->kill_reason;
  } else if (rt->exit_pending) {
    end = T_DONE;
  } else {
    end = T_FAILED;
    /* The failure goes to stderr, and its condition to joiners. */
    ot_report_error(rt, NULL, stderr);
    ot_value condition = oti_error_condition(rt);
    as_thread(me->object)->result = condition ? condition : OT_NIL;
  }
  oti_ports_abandon(rt, me->object);
  me->state = end;
  ot_value status = keyword(rt, state_name(me->state));
  as_thread(me->object)->status = status;
  as_thread(me->object)->thread = NULL;
  while (me->joiners.head) wake(rt, me->joiners.head, OT_TRUE);
  ot_value watchers = me->watchers;
  me->watchers = OT_EMPTY;
  notify_watchers(rt, me->object, watchers, me->state == T_DONE);
  /* exit from any thread ends the process: the primordial thread unwinds. */
  if (rt->exit_pending) {
    oti_thread* primordial = ts->primordial;
    if (primordial->state == T_RUNNABLE) unlink_from(&ts->run, primordial);
    primordial->state = T_WAITING;
    wake(rt, primordial, OT_NIL);
  }
  unregister(ts, me);
  /* Nothing runs on its stack any more: this is the C stack. */
  oti_exec_free(rt, &rt->exec);
  memset(&rt->exec, 0, sizeof(rt->exec));
  free_thread(me);
  ts->current = NULL;
  schedule(rt);
}

/* Send each (watcher . ref) in watchers {:exit object :ref ref :reason
 * reason}: :normal when the thread ended normally, else its result: the kill
 * reason or the condition. */
static void notify_watchers(ot_state* rt, ot_value object, ot_value watchers, bool normal) {
  /* The thread, the watchers left, the message, its reason and keys. */
  ot_value live[] = {object, watchers, OT_NIL, OT_NIL, OT_NIL, OT_NIL, OT_NIL};
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, live, 7);
  live[3] = normal ? keyword(rt, ":normal") : as_thread(live[0])->result;
  live[4] = keyword(rt, ":exit");
  live[5] = keyword(rt, ":ref");
  live[6] = keyword(rt, ":reason");
  bool ok = live[3] && live[4] && live[5] && live[6];
  for (; ok && oti_kind(live[1], K_PAIR); live[1] = oti_cdr(live[1])) {
    if (!as_thread(oti_car(oti_car(live[1])))->thread) continue;
    live[2] = oti_table_new(rt);
    bool made = live[2] && oti_table_set(rt, live[2], live[4], live[0]) &&
                oti_table_set(rt, live[2], live[5], oti_cdr(oti_car(live[1]))) &&
                oti_table_set(rt, live[2], live[6], live[3]);
    oti_thread* watcher = as_thread(oti_car(oti_car(live[1])))->thread;
    if (made && watcher && mailbox_push(rt, watcher, &live[2]) && watcher->mail_waiting)
      wake(rt, watcher, OT_TRUE);
  }
  oti_roots_pop(&rt->heap, &roots);
  oti_clear_error(rt);
}

/* (%spawn name f args): start a thread running (apply f args). */
static ot_value spawn_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%spawn", count, 3, 3)) return 0;
  if (!setup(rt)) return 0;
  oti_threads* ts = rt->threads;
  if (!oti_procedure(rt->stack[first + 1])) {
    oti_type_error(rt, "spawn", "a function", rt->stack[first + 1]);
    return 0;
  }
  if (!start_ticker(rt)) return 0;
  oti_thread* t = calloc(1, sizeof(*t));
  if (!t) return oti_fail(rt, "out of host memory");
  t->object = t->entry = t->args = t->wake_value = t->kill_reason = t->watchdog = t->queue_object =
      t->mailbox = OT_NIL;
  t->watchers = OT_EMPTY;
  t->resume = R_BEGIN;
  if (!oti_native_stack_new(rt, &t->exec.native)) {
    free(t);
    return 0;
  }
  if (!oti_grow(rt, (void**)&ts->all, &ts->capacity, ts->count + 1, sizeof(oti_thread*))) {
    oti_native_stack_free(rt, &t->exec.native);
    free_thread(t);
    return 0;
  }
  t->state = T_WAITING;
  ts->all[ts->count++] = t;
  t->entry = rt->stack[first + 1];
  t->args = rt->stack[first + 2];
  ot_value object = oti_alloc(rt, K_THREAD, 3, OTI_BYTES(oti_thread_obj, 3));
  if (!object) {
    unregister(ts, t);
    oti_native_stack_free(rt, &t->exec.native);
    free_thread(t);
    return 0;
  }
  as_thread(object)->name = rt->stack[first];
  as_thread(object)->result = as_thread(object)->status = OT_NIL;
  as_thread(object)->thread = t;
  t->object = object;
  if (!exec_init(rt, &t->exec)) {
    unregister(ts, t);
    oti_exec_free(rt, &t->exec);
    free_thread(t);
    return 0;
  }
  t->state = T_RUNNABLE;
  enqueue(&ts->run, t);
  return object;
}

static ot_value thread_value(ot_state* rt, ot_value v, const char* who) {
  if (oti_kind(v, K_THREAD)) return v;
  oti_type_error(rt, who, "a thread", v);
  return 0;
}

static ot_value self_builtin(ot_state* rt, size_t first, size_t count) {
  (void)first;
  if (!oti_check_arity(rt, "%self", count, 0, 0)) return 0;
  if (!setup(rt)) return 0;
  return rt->threads->current->object;
}

static ot_value yield_builtin(ot_state* rt, size_t first, size_t count) {
  (void)first;
  if (!oti_check_arity(rt, "%yield", count, 0, 0)) return 0;
  oti_threads* ts = rt->threads;
  if (!ts || retried(rt, NULL)) return OT_NIL;
  if (!can_switch(rt) || rt->atomic || (!ts->run.head && !ts->timer_count && !ts->fd_waiters))
    return OT_NIL;
  ts->current->state = T_RUNNABLE;
  enqueue(&ts->run, ts->current);
  return OTI_PARKED;
}

/* (%sleep deadline): park until then. Where a thread can't be switched,
 * such as while a module loads, the whole process waits. */
static ot_value sleep_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%sleep", count, 1, 1)) return 0;
  uint64_t deadline = 0;
  if (!deadline_arg(rt, "%sleep", rt->stack[first], &deadline)) return 0;
  if (rt->threads) retried(rt, NULL);
  if (!deadline) return OT_NIL;
  if (!rt->threads || !can_switch(rt) || rt->atomic) return block_until(rt, deadline) ? OT_NIL : 0;
  if (now(rt->threads) >= deadline) return OT_NIL;
  return wait_on(rt, NULL, OT_NIL, deadline);
}

/* (%wait-fds fds deadline): wait until one of fds is ready or the deadline
 * passes. fds is an array of fd, events pairs, flattened, where events has
 * bit 1 for reading and 2 for writing. Returns the ready ones the same way,
 * with bit 4 for an error or hangup, or :timeout. Where the thread can't be
 * switched, the whole process waits. */
static ot_value wait_fds_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%wait-fds", count, 2, 2)) return 0;
  if (!setup(rt)) return 0;
  ot_value list = rt->stack[first];
  uint64_t deadline = 0;
  if (!oti_kind(list, K_ARRAY)) {
    oti_type_error(rt, "%wait-fds", "an array", list);
    return 0;
  }
  if (!deadline_arg(rt, "%wait-fds", rt->stack[first + 1], &deadline)) return 0;
  oti_threads* ts = rt->threads;
  oti_thread* me = ts->current;
  retried(rt, NULL);
  size_t length = oti_as_array(list)->length;
  if (length % 2) return oti_fail_type(rt, "%wait-fds", "fd and event pairs", list);
  size_t n = length / 2;
  if (!oti_grow(rt, (void**)&me->fds, &me->fd_capacity, n ? n : 1, sizeof(struct pollfd))) return 0;
  for (size_t i = 0; i < n; i++) {
    ot_value fd = oti_as_array_data(oti_as_array(list)->data)->items[2 * i],
             events = oti_as_array_data(oti_as_array(list)->data)->items[2 * i + 1];
    if (!ot_is_int(fd) || ot_to_int(fd) < 0 || ot_to_int(fd) > INT32_MAX)
      return oti_fail_type(rt, "%wait-fds", "a file descriptor", fd);
    intptr_t e = ot_is_int(events) ? ot_to_int(events) : 0;
    if (e <= 0 || e > 3)
      return oti_fail_type(rt, "%wait-fds", "a read/write event mask (1, 2 or 3)", events);
    me->fds[i].fd = (int)ot_to_int(fd);
    me->fds[i].events = (short)((e & 1 ? POLLIN : 0) | (e & 2 ? POLLOUT : 0));
    me->fds[i].revents = 0;
  }
  me->fd_count = n;
  bool blocking = !can_switch(rt) || rt->atomic;
  for (;;) {
    int timeout = 0;
    if (blocking) {
      uint64_t t = now(ts);
      if (deadline && t >= deadline) return rt->threads->timeout;
      /* Short slices, so an interrupt is noticed. */
      timeout =
          deadline && deadline - t < 10000000u ? (int)((deadline - t + 999999u) / 1000000u) : 10;
    }
    int ready = poll(me->fds, (nfds_t)n, timeout);
    if (ready > 0) break;
    if (ready < 0 && errno != EINTR) return oti_fail(rt, "fd poll failed");
    if (!blocking) {
      if (deadline && now(ts) >= deadline) return rt->threads->timeout;
      ot_value result = wait_on(rt, NULL, OT_NIL, deadline);
      if (result == OTI_PARKED) {
        me->fd_waiting = true;
        ts->fd_waiters++;
      }
      return result;
    }
    if (!ot_poll_interrupt(rt)) return 0;
  }
  size_t base = rt->sp, m = 0;
  if (!oti_stack(rt, base + 2 * n)) return 0;
  for (size_t i = 0; i < n; i++) {
    short r = me->fds[i].revents;
    if (!r) continue;
    intptr_t e =
        (r & POLLIN ? 1 : 0) | (r & POLLOUT ? 2 : 0) | (r & (POLLERR | POLLHUP | POLLNVAL) ? 4 : 0);
    rt->stack[base + m++] = ot_int(me->fds[i].fd);
    rt->stack[base + m++] = ot_int(e);
  }
  rt->sp = base + m;
  ot_value result = oti_array_from(rt, base, m);
  rt->sp = base;
  return result;
}

/* (%thread-join t deadline): #t once t has finished, :timeout when the
 * deadline passes first. */
static ot_value join_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%thread-join", count, 2, 2)) return 0;
  ot_value v = thread_value(rt, rt->stack[first], "thread/join");
  if (!v) return 0;
  uint64_t deadline = 0;
  if (!deadline_arg(rt, "%thread-join", rt->stack[first + 1], &deadline)) return 0;
  if (rt->threads) retried(rt, NULL);
  oti_thread* t = as_thread(v)->thread;
  if (!t || !rt->threads) return OT_TRUE;
  if (t == rt->threads->current) return oti_fail(rt, "a thread cannot join itself");
  if (deadline && now(rt->threads) >= deadline) return rt->threads->timeout;
  return wait_on(rt, &t->joiners, OT_NIL, deadline);
}

static ot_value status_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%thread-status", count, 1, 1)) return 0;
  ot_value v = thread_value(rt, rt->stack[first], "thread/status");
  if (!v) return 0;
  oti_thread* t = as_thread(v)->thread;
  return t ? keyword(rt, state_name(t->state)) : as_thread(v)->status;
}

static ot_value result_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%thread-result", count, 1, 1)) return 0;
  ot_value v = thread_value(rt, rt->stack[first], "thread");
  return v ? as_thread(v)->result : 0;
}

ot_value oti_thread_name(ot_value thread) { return as_thread(thread)->name; }

static ot_value name_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%thread-name", count, 1, 1)) return 0;
  ot_value v = thread_value(rt, rt->stack[first], "thread");
  return v ? as_thread(v)->name : 0;
}

/* Live threads, as an array; with daemons? #f, those join-all waits for:
 * all but daemons and the caller. */
static ot_value threads_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%threads", count, 1, 1)) return 0;
  bool all = oti_truth(rt->stack[first]);
  if (!setup(rt)) return 0;
  oti_threads* ts = rt->threads;
  size_t base = rt->sp, n = 0;
  if (!oti_stack(rt, base + ts->count)) return 0;
  for (size_t i = 0; i < ts->count; i++)
    if (all || (!ts->all[i]->daemon && ts->all[i] != ts->current))
      rt->stack[base + n++] = ts->all[i]->object;
  rt->sp = base + n;
  ot_value result = oti_array_from(rt, base, n);
  rt->sp = base;
  return result;
}

static ot_value daemon_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%thread-daemon", count, 1, 1)) return 0;
  ot_value v = thread_value(rt, rt->stack[first], "thread/daemon!");
  if (!v) return 0;
  if (as_thread(v)->thread) as_thread(v)->thread->daemon = true;
  return v;
}

/* (%thread-kill t reason): make t unwind, running its cleanups; try can't
 * catch it. Killing yourself unwinds at once. */
static ot_value kill_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%thread-kill", count, 2, 2)) return 0;
  ot_value v = thread_value(rt, rt->stack[first], "thread/kill!");
  if (!v) return 0;
  oti_thread* t = as_thread(v)->thread;
  if (!t || !rt->threads || t->kill_pending) return v;
  if (t == rt->threads->primordial) return oti_fail(rt, "the main thread cannot be killed");
  t->kill_reason = rt->stack[first + 1];
  if (t == rt->threads->current) {
    rt->interrupted = true;
    return oti_fail(rt, "thread killed");
  }
  t->kill_pending = true;
  wake(rt, t, OT_NIL);
  return v;
}

/* (%thread-interrupt t thunk): queue thunk to run on t at its next safe
 * point, or as it wakes: a parked thread is woken for it. Queued thunks run
 * one at a time, in order. On the running thread it runs now, unless an
 * interrupt is already running there or queued before it. */
static ot_value interrupt_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%thread-interrupt", count, 2, 2)) return 0;
  ot_value v = thread_value(rt, rt->stack[first], "thread/interrupt!");
  if (!v) return 0;
  oti_thread* t = as_thread(v)->thread;
  if (!t || !rt->threads) return OT_FALSE;
  if (t == rt->threads->current) {
    if (retried(rt, NULL)) return OT_TRUE;
    if (!can_switch(rt) || rt->atomic)
      return oti_native_invoke(rt, rt->stack[first + 1], 0) ? OT_TRUE : 0;
    if (!push_interrupt(rt, t, rt->stack[first + 1])) return 0;
    t->state = T_RUNNABLE;
    enqueue(&rt->threads->run, t);
    return OTI_PARKED;
  }
  if (!push_interrupt(rt, t, rt->stack[first + 1])) return 0;
  wake(rt, t, OT_NIL);
  return OT_TRUE;
}

/* Absolute monotonic milliseconds, matching dev/%clock. A deadline belongs
 * to its target thread and fires once; zero disables it, -1 queries it. */
static ot_value watchdog_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%thread-watchdog", count, 2, 2)) return 0;
  if (!ot_is_int(rt->stack[first]))
    return oti_fail_type(rt, "%thread-watchdog", "a deadline in milliseconds", rt->stack[first]);
  if (!setup(rt)) return 0;
  oti_thread* me = rt->threads->current;
  intptr_t ms = ot_to_int(rt->stack[first]);
  if (ms == -1) return ot_int((intptr_t)(me->watchdog_at / 1000000u));
  if (ms < 0 || (uint64_t)ms > UINT64_MAX / 1000000u)
    return oti_fail(rt, "invalid watchdog deadline");
  if (ms && !oti_procedure(rt->stack[first + 1]))
    return oti_fail_type(rt, "%thread-watchdog", "a procedure", rt->stack[first + 1]);
  if (ms && !start_ticker(rt)) return 0;
  me->watchdog_at = (uint64_t)ms * 1000000u;
  me->watchdog = rt->stack[first + 1];
  if (ms) rt->threads->watchdogs = true;
  return OT_NIL;
}

/* (%monitor t ref): send the caller {:exit t :ref ref :reason r} when t ends,
 * at once if it has. */
static ot_value monitor_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%monitor", count, 2, 2)) return 0;
  ot_value v = thread_value(rt, rt->stack[first], "actor/monitor");
  if (!v || !setup(rt)) return 0;
  ot_value done = keyword(rt, ":done");
  if (!done) return 0;
  bool normal = as_thread(rt->stack[first])->status == done;
  ot_value entry = oti_cons(rt, rt->threads->current->object, rt->stack[first + 1]);
  if (!entry) return 0;
  oti_thread* t = as_thread(rt->stack[first])->thread;
  ot_value list = oti_cons(rt, entry, t ? t->watchers : OT_EMPTY);
  if (!list) return 0;
  t = as_thread(rt->stack[first])->thread;
  if (t) {
    t->watchers = list;
    return OT_NIL;
  }
  /* Already finished: the message goes now. */
  notify_watchers(rt, rt->stack[first], list, normal);
  return OT_NIL;
}

/* (%demonitor t ref): stop the caller's monitor with ref. */
static ot_value demonitor_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%demonitor", count, 2, 2)) return 0;
  ot_value v = thread_value(rt, rt->stack[first], "actor/demonitor");
  if (!v) return 0;
  oti_thread* t = as_thread(v)->thread;
  if (!t) return OT_NIL;
  ot_value* link = &t->watchers;
  while (oti_kind(*link, K_PAIR)) {
    ot_value entry = oti_car(*link);
    if (oti_cdr(entry) == rt->stack[first + 1]) *link = oti_cdr(*link);
    else link = &oti_as_pair(*link)->cdr;
  }
  return OT_NIL;
}

/* --- Wait queues and atomic sections, for Otium's mutexes and condvars ---- */

static ot_value make_waitq_builtin(ot_state* rt, size_t first, size_t count) {
  (void)first;
  if (!oti_check_arity(rt, "%make-waitq", count, 0, 0)) return 0;
  if (!setup(rt)) return 0;
  ot_value v = oti_alloc(rt, K_WAITQ, 0, OTI_BYTES(oti_waitq_obj, 0));
  if (!v) return 0;
  ((oti_object_header*)v)->gc |= OTI_GC_PINNED;
  OTI_CAST(oti_waitq_obj, K_WAITQ, v)->queue = (oti_waitq){0};
  return v;
}

static oti_waitq* waitq_arg(ot_state* rt, ot_value v) {
  if (oti_kind(v, K_WAITQ)) return &OTI_CAST(oti_waitq_obj, K_WAITQ, v)->queue;
  oti_type_error(rt, "wait queue", "a wait queue", v);
  return NULL;
}

ot_value oti_thread_current(ot_state* rt) {
  return rt->threads ? rt->threads->current->object : OT_NIL;
}

/* Port I/O parks only where waiting would not break an atomic section; there
 * it blocks the process, as it always has. */
bool oti_thread_can_wait(ot_state* rt) { return rt->threads && !rt->atomic && can_switch(rt); }

bool oti_thread_parked(ot_state* rt) {
  return rt->threads && rt->threads->current->state == T_WAITING;
}

void oti_thread_io_retry(ot_state* rt) {
  if (rt->threads) retried(rt, NULL);
}

ot_value oti_thread_make_waitq(ot_state* rt) { return make_waitq_builtin(rt, 0, 0); }

void oti_thread_io_wake(ot_state* rt, ot_value queue) {
  if (queue == OT_NIL) return;
  oti_waitq* q = waitq_arg(rt, queue);
  while (q && q->head) wake(rt, q->head, OT_TRUE);
}

ot_value oti_thread_io_wait(ot_state* rt, ot_value queue, int fd, bool writing, uint64_t delay_ns) {
  oti_thread* me = rt->threads->current;
  if (!oti_grow(rt, (void**)&me->fds, &me->fd_capacity, 1, sizeof(struct pollfd))) return 0;
  me->fds[0] = (struct pollfd){.fd = fd, .events = writing ? POLLOUT : POLLIN};
  me->fd_count = fd >= 0 ? 1 : 0;
  oti_waitq* q = waitq_arg(rt, queue);
  if (!q) return 0;
  ot_value result = wait_on(rt, q, queue, delay_ns ? now(rt->threads) + delay_ns : 0);
  if (result == OTI_PARKED && fd >= 0) {
    me->fd_waiting = true;
    rt->threads->fd_waiters++;
  }
  return result;
}

/* (%park q deadline): wait on q, returning what woke it: the waker's value,
 * :timeout, or nil for an interrupt. An atomic section is released while
 * waiting and taken again after, which makes check-then-park safe. */
static ot_value park_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%park", count, 2, 2)) return 0;
  if (!setup(rt)) return 0;
  oti_waitq* q = waitq_arg(rt, rt->stack[first]);
  uint64_t deadline = 0;
  if (!q || !deadline_arg(rt, "%park", rt->stack[first + 1], &deadline)) return 0;
  oti_thread* me = rt->threads->current;
  ot_value woke;
  if (retried(rt, &woke)) {
    rt->atomic = me->saved_atomic;
    return woke;
  }
  /* Released before waiting, so wait_on allows it. */
  size_t atomic = rt->atomic;
  rt->atomic = 0;
  ot_value result = wait_on(rt, q, rt->stack[first], deadline);
  if (result == OTI_PARKED) me->saved_atomic = atomic;
  else rt->atomic = atomic;
  return result;
}

static ot_value wake_one_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%wake-one", count, 1, 1)) return 0;
  oti_waitq* q = waitq_arg(rt, rt->stack[first]);
  if (!q) return 0;
  if (!q->head) return OT_FALSE;
  wake(rt, q->head, OT_TRUE);
  return OT_TRUE;
}

static ot_value wake_all_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%wake-all", count, 1, 1)) return 0;
  oti_waitq* q = waitq_arg(rt, rt->stack[first]);
  if (!q) return 0;
  while (q->head) wake(rt, q->head, OT_TRUE);
  return OT_NIL;
}

/* (%atomic #t) enters a section no other thread preempts; (%atomic #f)
 * leaves it. */
static ot_value atomic_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%atomic", count, 1, 1)) return 0;
  if (rt->stack[first] == OT_TRUE) rt->atomic++;
  else if (rt->atomic) rt->atomic--;
  return OT_NIL;
}

/* --- Mailboxes ---------------------------------------------------------- */

/* (%send t message): append to t's mailbox; #f when t has finished. */
static ot_value send_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%send", count, 2, 2)) return 0;
  ot_value v = thread_value(rt, rt->stack[first], "send");
  if (!v) return 0;
  oti_thread* t = as_thread(v)->thread;
  if (!t) return OT_FALSE;
  if (!mailbox_push(rt, t, &rt->stack[first + 1])) return 0;
  if (t->mail_waiting) wake(rt, t, OT_TRUE);
  return OT_TRUE;
}

/* (%mailbox-next deadline): the next message after the cursor, waiting for
 * one until the deadline from %thread-deadline; :timeout when it passes.
 * One receive has one deadline however many messages it skips. */
static ot_value mailbox_next_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%mailbox-next", count, 1, 1)) return 0;
  if (!setup(rt)) return 0;
  uint64_t deadline = 0;
  if (!deadline_arg(rt, "%mailbox-next", rt->stack[first], &deadline)) return 0;
  oti_threads* ts = rt->threads;
  oti_thread* me = ts->current;
  retried(rt, NULL);
  if (me->cursor < me->mailbox_count) return mail(me)[me->cursor++];
  if (deadline && now(ts) >= deadline) return rt->threads->timeout;
  ot_value result = wait_on(rt, NULL, OT_NIL, deadline);
  if (result == OTI_PARKED) me->mail_waiting = true;
  return result;
}

/* Remove the message the last %mailbox-next returned, so the next scan
 * starts from the beginning. */
static ot_value mailbox_take_builtin(ot_state* rt, size_t first, size_t count) {
  (void)first;
  if (!oti_check_arity(rt, "%mailbox-take", count, 0, 0)) return 0;
  if (!setup(rt)) return 0;
  oti_thread* me = rt->threads->current;
  if (me->cursor) {
    size_t at = me->cursor - 1;
    mailbox_remove(me, at);
    for (oti_interruption* saved = me->interruptions; saved; saved = saved->previous) {
      if (saved->cursor && at < saved->cursor) {
        if (at == saved->cursor - 1) saved->cursor = 0;
        else saved->cursor--;
      }
    }
  }
  me->cursor = 0;
  return OT_NIL;
}

static ot_value mailbox_rewind_builtin(ot_state* rt, size_t first, size_t count) {
  (void)first;
  if (!oti_check_arity(rt, "%mailbox-rewind", count, 0, 0)) return 0;
  if (!setup(rt)) return 0;
  rt->threads->current->cursor = 0;
  return OT_NIL;
}

/* (%thread-deadline seconds): an absolute deadline for the waiting
 * builtins, or nil. Virtual under the test scheduler, so it sets that up. */
static ot_value deadline_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%thread-deadline", count, 1, 1)) return 0;
  if (!setup(rt)) return 0;
  uint64_t deadline = 0;
  if (!deadline_after(rt, "%thread-deadline", rt->stack[first], &deadline)) return 0;
  return deadline ? ot_int((intptr_t)deadline) : OT_NIL;
}

/* Seconds on the scheduler's clock, virtual under the test scheduler. */
static ot_value clock_builtin(ot_state* rt, size_t first, size_t count) {
  (void)first;
  if (!oti_check_arity(rt, "%scheduler-clock", count, 0, 0)) return 0;
  return oti_float(rt, (double)now(rt->threads) / 1e9);
}

/* (%thread-idle-ms): how long the running thread may block outside the
 * scheduler, as a UI loop does waiting for events, before another thread
 * needs to run. 0 when one is runnable, the milliseconds to the next timer or
 * watchdog, or nil when nothing is due. */
static ot_value idle_ms_builtin(ot_state* rt, size_t first, size_t count) {
  (void)first;
  if (!oti_check_arity(rt, "%thread-idle-ms", count, 0, 0)) return 0;
  oti_threads* ts = rt->threads;
  if (!ts) return OT_NIL;
  if (ts->run.head) return ot_int(0);
  int ms = idle_timeout(ts);
  return ms < 0 ? OT_NIL : ot_int(ms);
}

/* (%thread-waiting t): what t is parked on, as [kind target until], or nil
 * when it isn't waiting. kind is :join, with the thread joined; :receive;
 * :wait-queue, with the queue; :io, with an array of the fds; or :sleep.
 * until is the deadline on the scheduler clock in seconds, or nil. */
static ot_value waiting_builtin(ot_state* rt, size_t first, size_t count) {
  if (!oti_check_arity(rt, "%thread-waiting", count, 1, 1)) return 0;
  ot_value v = thread_value(rt, rt->stack[first], "thread/waiting-on");
  if (!v) return 0;
  oti_thread* t = as_thread(v)->thread;
  if (!t || !rt->threads || t->state != T_WAITING) return OT_NIL;
  size_t base = rt->sp, fds = t->fd_waiting ? t->fd_count : 0;
  if (!oti_stack(rt, base + 3 + fds)) return 0;
  const char* kind = ":sleep";
  rt->stack[base] = rt->stack[base + 1] = rt->stack[base + 2] = OT_NIL;
  rt->sp = base + 3;
  ot_value result = 0;
  if (t->fd_waiting) {
    kind = ":io";
    for (size_t i = 0; i < fds; i++) rt->stack[base + 3 + i] = ot_int(t->fds[i].fd);
    rt->sp = base + 3 + fds;
    ot_value list = oti_array_from(rt, base + 3, fds);
    rt->sp = base + 3;
    if (!list) goto done;
    rt->stack[base + 1] = list;
  } else if (t->mail_waiting) {
    kind = ":receive";
  } else if (t->queue && t->queue_object == OT_NIL) {
    /* Only a thread's joiners queue has no object. */
    kind = ":join";
    rt->stack[base + 1] = ((oti_thread*)((char*)t->queue - offsetof(oti_thread, joiners)))->object;
  } else if (t->queue) {
    kind = ":wait-queue";
    rt->stack[base + 1] = t->queue_object;
  }
  if (t->timed) {
    ot_value until = oti_float(rt, (double)t->deadline / 1e9);
    if (!until) goto done;
    rt->stack[base + 2] = until;
  }
  ot_value name = keyword(rt, kind);
  if (!name) goto done;
  rt->stack[base] = name;
  result = oti_array_from(rt, base, 3);
done:
  rt->sp = base;
  return result;
}

#define THREAD_BUILTIN(id, name, fn) {id, name, fn},
#else
#define THREAD_BUILTIN(id, name, fn) {id, name, no_threads},

void oti_visit_threads(ot_state* rt, oti_root_visitor visit, void* context) {
  (void)rt;
  (void)visit;
  (void)context;
}

void oti_threads_destroy(ot_state* rt) { (void)rt; }

bool oti_threads_grow_args(ot_state* rt) {
  (void)rt;
  return true;
}

size_t oti_thread_count(ot_state* rt) {
  (void)rt;
  return 1;
}

bool oti_thread_foreground(ot_state* rt) {
  (void)rt;
  return true;
}

ot_value oti_thread_current(ot_state* rt) {
  (void)rt;
  return OT_NIL;
}

ot_value oti_thread_name(ot_value thread) {
  (void)thread;
  return OT_NIL;
}

bool oti_thread_can_wait(ot_state* rt) {
  (void)rt;
  return false;
}

bool oti_thread_parked(ot_state* rt) {
  (void)rt;
  return false;
}

void oti_thread_io_retry(ot_state* rt) { (void)rt; }

ot_value oti_thread_make_waitq(ot_state* rt) {
  (void)rt;
  return 0;
}

void oti_thread_io_wake(ot_state* rt, ot_value queue) {
  (void)rt;
  (void)queue;
}

ot_value oti_thread_io_wait(ot_state* rt, ot_value queue, int fd, bool writing, uint64_t delay_ns) {
  (void)rt;
  (void)queue;
  (void)fd;
  (void)writing;
  (void)delay_ns;
  return 0;
}

static ot_value no_threads(ot_state* rt, size_t first, size_t count) {
  (void)first;
  (void)count;
  return oti_fail(rt, "threads need native code, which this build lacks");
}

/* With no other threads, yielding has nothing to do and nothing is due. */
static ot_value yield_builtin(ot_state* rt, size_t first, size_t count) {
  (void)first;
  if (!oti_check_arity(rt, "%yield", count, 0, 0)) return 0;
  return OT_NIL;
}

static ot_value idle_ms_builtin(ot_state* rt, size_t first, size_t count) {
  (void)first;
  if (!oti_check_arity(rt, "%thread-idle-ms", count, 0, 0)) return 0;
  return OT_NIL;
}
#endif

const oti_builtin_def oti_thread_builtins[] = {
    THREAD_BUILTIN(B_SPAWN, "%spawn", spawn_builtin)
        THREAD_BUILTIN(B_SELF, "%self", self_builtin){B_YIELD, "%yield", yield_builtin},
    THREAD_BUILTIN(B_SLEEP, "%sleep", sleep_builtin) THREAD_BUILTIN(
        B_THREAD_JOIN, "%thread-join",
        join_builtin) THREAD_BUILTIN(B_THREAD_STATUS, "%thread-status", status_builtin)
        THREAD_BUILTIN(B_THREAD_RESULT, "%thread-result", result_builtin) THREAD_BUILTIN(
            B_THREAD_NAME, "%thread-name", name_builtin) THREAD_BUILTIN(B_THREADS, "%threads",
                                                                        threads_builtin)
            THREAD_BUILTIN(B_THREAD_DAEMON, "%thread-daemon", daemon_builtin) THREAD_BUILTIN(
                B_THREAD_KILL, "%thread-kill",
                kill_builtin) THREAD_BUILTIN(B_MAKE_WAITQ, "%make-waitq",
                                             make_waitq_builtin) THREAD_BUILTIN(B_PARK, "%park",
                                                                                park_builtin)
                THREAD_BUILTIN(B_WAKE_ONE, "%wake-one", wake_one_builtin) THREAD_BUILTIN(
                    B_WAKE_ALL, "%wake-all", wake_all_builtin) THREAD_BUILTIN(B_ATOMIC, "%atomic",
                                                                              atomic_builtin)
                    THREAD_BUILTIN(B_SEND, "%send", send_builtin) THREAD_BUILTIN(
                        B_MAILBOX_NEXT, "%mailbox-next",
                        mailbox_next_builtin) THREAD_BUILTIN(B_MAILBOX_TAKE, "%mailbox-take",
                                                             mailbox_take_builtin)
                        THREAD_BUILTIN(B_MAILBOX_REWIND, "%mailbox-rewind", mailbox_rewind_builtin)
                            THREAD_BUILTIN(B_THREAD_DEADLINE, "%thread-deadline", deadline_builtin)
                                THREAD_BUILTIN(B_SCHEDULER_CLOCK, "%scheduler-clock",
                                               clock_builtin) THREAD_BUILTIN(B_THREAD_INTERRUPT,
                                                                             "%thread-interrupt",
                                                                             interrupt_builtin)
                                    THREAD_BUILTIN(B_MONITOR, "%monitor", monitor_builtin)
                                        THREAD_BUILTIN(B_DEMONITOR, "%demonitor", demonitor_builtin)
                                            THREAD_BUILTIN(B_THREAD_WATCHDOG, "%thread-watchdog",
                                                           watchdog_builtin)
                                                THREAD_BUILTIN(B_WAIT_FDS, "%wait-fds",
                                                               wait_fds_builtin){B_THREAD_IDLE_MS,
                                                                                 "%thread-idle-ms",
                                                                                 idle_ms_builtin},
    THREAD_BUILTIN(B_THREAD_WAITING, "%thread-waiting", waiting_builtin){0, NULL, NULL},
};
