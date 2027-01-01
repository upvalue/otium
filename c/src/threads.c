#include "internal.h"

/* Green threads: many threads of Otium code on one native thread.
 *
 * Both engines share the scheduler and differ in how a switched thread goes
 * on. On the VM, whose execution state is all in the exec block, the
 * outermost run loop (oti_drive) carries on with whichever exec the
 * scheduler leaves in place. Native code is jumped into, as follows.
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
 * The run queue is FIFO, timers are a heap by deadline, and a waiting
 * thread is on at most one wait queue and the timer heap; waking takes it
 * off both, so a timeout and a wake can't both happen. The heap also holds
 * the timers %timer-start makes, which run a function when they are due.
 * Preemption is a ticker that trips the poll limit every millisecond; the
 * runtime checks its queues and deadlines before yielding. With
 * OTIUM_SCHED=seed[:slice] the scheduler is deterministic instead, for
 * tests: every poll counts towards a slice of that many polls (random from
 * the seed when not given), the next thread is chosen at random, and time
 * is virtual, jumping to the next deadline when nothing can run. A build
 * without native threads uses the host's ticker if it has one
 * (OTIUM_HOST_TICKER). Otherwise it counts polls the same way, a long slice
 * at a time, which makes every poll slow. */

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if !defined(OTIUM_FREESTANDING) && !defined(__EMSCRIPTEN__)
#define OTI_TICKER 1
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#elif defined(OTIUM_HOST_SOCKETS)
#include <sys/poll.h>
#else
/* No descriptor is ever ready here, so polling is only waiting. */
struct pollfd {
  int fd;
  short events, revents;
};

typedef size_t nfds_t;

enum { POLLIN = 1, POLLOUT = 4, POLLERR = 8, POLLHUP = 16, POLLNVAL = 32 };
#endif

/* Polls in a slice where there's no ticker. */
#define POLL_SLICE 2000

typedef enum { T_RUNNABLE, T_RUNNING, T_WAITING, T_DONE, T_FAILED, T_KILLED } oti_thread_state;

/* How a thread that isn't running continues. */
typedef enum { R_BEGIN, R_REDISPATCH, R_RETURN } oti_resume;

typedef struct oti_thread oti_thread;

typedef struct oti_interruption {
  struct oti_interruption* previous;
  oti_exec exec;
  oti_resume resume;
  ot_value entry, args, wake_value;
  size_t saved_atomic;
  bool woken;
} oti_interruption;

/* A wait queue: threads parked until something wakes them. poll_round and
 * poll_slot mark where poll_fds put its fd in this round. */
typedef struct {
  oti_thread *head, *tail;
  uint64_t poll_round;
  size_t poll_slot;
} oti_waitq;

/* An entry in the timer heap. */
typedef struct {
  uint64_t deadline;
  /* The order it was added in, which breaks ties between equal deadlines. */
  uint64_t order;
  /* Where it is in the heap while active. */
  size_t index;
  bool active;
  /* The parked thread to wake, or NULL when this is part of an oti_alarm. */
  oti_thread* sleeper;
} oti_timer;

/* A timer %timer-start made, freed once it is due or cancelled. When due it
 * interrupts target with thunk, or when thread is set, starts that thread,
 * which until then is in no list and has no native stack. */
typedef struct oti_alarm oti_alarm;

struct oti_alarm {
  oti_timer timer;
  ot_value object, target, thunk;
  oti_thread* thread;
  oti_alarm* next_free;
};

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
  oti_thread_state state;
  /* Links on the run queue or the wait queue it is parked on. */
  oti_thread *next, *prev;
  oti_waitq* queue;
  /* Active while it is parked with a deadline. */
  oti_timer timer;
  /* The wait queue object queue is part of, kept alive while this thread is
   * parked on it, or nil for a queue in a thread record. */
  ot_value queue_object;
  /* woken: the parked builtin call is being dispatched again. */
  bool daemon, kill_pending, woken;
  /* The atomic depth %park released for its wait. */
  size_t saved_atomic;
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
  /* A binary heap, earliest deadline first. */
  oti_timer** timers;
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
  unsigned unpolled; /* Switches since then under the test scheduler. */
  /* Whether any thread may have a watchdog deadline, to skip the scan. */
  bool watchdogs;
  /* Keywords the scheduler compares and returns, interned once at setup. */
  ot_value deadlock, timeout;
  /* What %thread-exit-hook set: called with each ending thread that has
   * Otium state, or nil. */
  ot_value exit_hook;
  _Atomic sig_atomic_t preempt;
#ifdef OTI_TICKER
  pthread_t ticker;
#endif
  _Atomic bool stop;
  bool ticking;
  /* Recycled oti_alarm structs to avoid heap churn on periodic timers. */
  oti_alarm* free_alarms;
  size_t free_alarm_count;
  /* The deterministic test scheduler. */
  bool test;
  uint64_t seed, slice, budget, now;
};

/* data is Otium's per-thread state, such as its mailbox (thread.ot),
 * cleared when the thread ends. */
typedef struct {
  oti_object_header header;
  ot_value name, result, status, data;
  /* NULL once the thread has finished. */
  oti_thread* thread;
} oti_thread_obj;

OTI_LAYOUT(oti_thread_obj, 4, thread);

/* The queue is part of the object, which is pinned, so a parked thread's
 * queue pointer stays good; the thread's queue_object keeps it alive. */
typedef struct {
  oti_object_header header;
  oti_waitq queue;
} oti_waitq_obj;

OTI_LAYOUT(oti_waitq_obj, 0, queue);

/* What %timer-start returns. alarm is NULL once it is due or cancelled. */
typedef struct {
  oti_object_header header;
  oti_alarm* alarm;
} oti_timer_obj;

OTI_LAYOUT(oti_timer_obj, 0, alarm);

/* --- Time ----------------------------------------------------------------- */

static uint64_t now(const oti_threads* ts) {
  if (ts && ts->test) return ts->now;
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

static void pause_for(uint64_t ns) {
#ifdef OTI_TICKER
  struct timespec pause = {(time_t)(ns / 1000000000u), (long)(ns % 1000000000u)};
  nanosleep(&pause, NULL);
#elif defined(OTIUM_HOST_SLEEP)
  ot_host_sleep(ns);
#else
  for (uint64_t end = now(NULL) + ns; now(NULL) < end;) {}
#endif
}

#if defined(OTIUM_HOST_SOCKETS) && !defined(OTI_TICKER)
/* poll, but short, so the caller sees an interrupt, and without the wake pipe,
 * which is -1 here: ESP-IDF's poll looks that up in its sets. */
static int poll_briefly(struct pollfd* fds, nfds_t count, int timeout_ms) {
  for (; count && fds->fd < 0; fds++, count--) fds->revents = 0;
  if (timeout_ms < 0 || timeout_ms > 10) timeout_ms = 10;
  if (count) return poll(fds, count, timeout_ms);
  if (timeout_ms) pause_for(timeout_ms * 1000000ull);
  return 0;
}

#define poll poll_briefly
#elif !defined(OTI_TICKER)
static int poll(struct pollfd* fds, nfds_t count, int timeout_ms) {
  for (nfds_t i = 0; i < count; i++) fds[i].revents = 0;
  /* Short, so the caller sees an interrupt. */
  if (timeout_ms) pause_for(timeout_ms > 0 && timeout_ms < 10 ? timeout_ms * 1000000ull : 10000000);
  return 0;
}
#endif

/* Whether every poll counts towards a slice, rather than a ticker's. */
static bool counts_polls(const oti_threads* ts) {
#if defined(OTI_TICKER) || defined(OTIUM_HOST_TICKER)
  return ts->test;
#else
  (void)ts;
  return true;
#endif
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
  if (!oti_is_integer(v) || oti_integer_value(v) <= 0)
    return oti_type_error(rt, who, "a deadline from %thread-deadline", v);
  *deadline = (uint64_t)oti_integer_value(v);
  return true;
}

/* --- Queues -------------------------------------------------------------- */

static void queue_add(oti_waitq* q, oti_thread* t) {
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

static bool timer_before(const oti_timer* a, const oti_timer* b) {
  return a->deadline < b->deadline || (a->deadline == b->deadline && a->order < b->order);
}

static void timer_place(oti_threads* ts, size_t i, oti_timer* t) {
  ts->timers[i] = t;
  t->index = i;
}

/* Move t, at i, up or down the heap to where it belongs. */
static void timer_settle(oti_threads* ts, size_t i, oti_timer* t) {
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

static bool add_timer(ot_state* rt, oti_timer* t, uint64_t deadline) {
  oti_threads* ts = rt->threads;
  if (!oti_grow(rt, (void**)&ts->timers, &ts->timer_capacity, ts->timer_count + 1,
                sizeof(oti_timer*)))
    return false;
  t->deadline = deadline;
  t->order = ts->timer_order++;
  timer_settle(ts, ts->timer_count++, t);
  t->active = true;
  return true;
}

static void remove_timer(oti_threads* ts, oti_timer* t) {
  if (!t->active) return;
  oti_timer* last = ts->timers[--ts->timer_count];
  if (last != t) timer_settle(ts, t->index, last);
  t->active = false;
}

/* The alarm t is part of, or NULL for a parked thread's timer. */
static oti_alarm* alarm_of(oti_timer* t) { return t->sleeper ? NULL : (oti_alarm*)t; }

/* Make a parked thread runnable, its wait ending with value. */
static void wake(ot_state* rt, oti_thread* t, ot_value value) {
  oti_threads* ts = rt->threads;
  if (t->state != T_WAITING) return;
  if (t->queue) {
    unlink_from(t->queue, t);
    t->queue = NULL;
    t->queue_object = OT_NIL;
  }
  remove_timer(ts, &t->timer);
  if (t->fd_waiting) {
    t->fd_waiting = false;
    ts->fd_waiters--;
  }
  t->wake_value = value;
  t->state = T_RUNNABLE;
  queue_add(&ts->run, t);
}

/* --- Thread objects and the registry -------------------------------------- */

static oti_thread_obj* as_thread(ot_value v) { return OTI_CAST(oti_thread_obj, K_THREAD, v); }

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
  for (oti_interruption* i = t->interruptions; i; i = i->previous) {
    oti_visit_exec(rt, &i->exec, visit, context);
    visit(context, &i->entry);
    visit(context, &i->args);
    visit(context, &i->wake_value);
  }
  if (t != rt->threads->current && t->state < T_DONE) oti_visit_exec(rt, &t->exec, visit, context);
}

void oti_visit_threads(ot_state* rt, oti_root_visitor visit, void* context) {
  oti_threads* ts = rt->threads;
  if (!ts) return;
  visit(context, &ts->deadlock);
  visit(context, &ts->timeout);
  visit(context, &ts->exit_hook);
  for (size_t i = 0; i < ts->count; i++) visit_thread(rt, ts->all[i], visit, context);
  for (size_t i = 0; i < ts->timer_count; i++) {
    oti_alarm* a = alarm_of(ts->timers[i]);
    if (!a) continue;
    visit(context, &a->object);
    visit(context, &a->target);
    visit(context, &a->thunk);
    if (a->thread) visit_thread(rt, a->thread, visit, context);
  }
}

static void free_thread(oti_thread* t) {
  free(t->interrupts);
  free(t->fds);
  free(t);
}

static oti_alarm* alloc_alarm(oti_threads* ts) {
  if (ts->free_alarms) {
    oti_alarm* a = ts->free_alarms;
    ts->free_alarms = a->next_free;
    ts->free_alarm_count--;
    *a = (oti_alarm){0};
    return a;
  }
  return calloc(1, sizeof(oti_alarm));
}

/* Free or recycle a, with its thread if that hasn't been handed over. */
static void discard_alarm(ot_state* rt, oti_alarm* a, bool recycle) {
  if (a->thread) {
    oti_exec_free(rt, &a->thread->exec);
    free_thread(a->thread);
    a->thread = NULL;
  }
  if (recycle && rt->threads && rt->threads->free_alarm_count < 16) {
    a->next_free = rt->threads->free_alarms;
    rt->threads->free_alarms = a;
    rt->threads->free_alarm_count++;
    return;
  }
  free(a);
}

/* Take a out of the heap and recycle it. */
static void free_alarm(ot_state* rt, oti_alarm* a) {
  remove_timer(rt->threads, &a->timer);
  if (a->object != OT_NIL) OTI_CAST(oti_timer_obj, K_TIMER, a->object)->alarm = NULL;
  discard_alarm(rt, a, true);
}

static void unregister(oti_threads* ts, oti_thread* t) {
  for (size_t i = 0; i < ts->count; i++)
    if (ts->all[i] == t) {
      ts->all[i] = ts->all[--ts->count];
      return;
    }
}

/* --- Preemption ---------------------------------------------------------- */

/* The ticker trips the poll limit every millisecond. Only the runtime
 * thread reads scheduler queues; the pthread touches atomic words only. */
#ifdef OTI_TICKER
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
#elif defined(OTIUM_HOST_TICKER)
static void host_tick(void* data) {
  ot_state* rt = data;
  rt->threads->preempt = 1;
  __atomic_store_n(&rt->poll_limit, UINTPTR_MAX, __ATOMIC_RELAXED);
}
#endif

static bool start_ticker(ot_state* rt) {
  oti_threads* ts = rt->threads;
  if (counts_polls(ts)) {
    __atomic_store_n(&rt->poll_limit, UINTPTR_MAX, __ATOMIC_RELAXED);
    return true;
  }
#ifdef OTI_TICKER
  if (ts->ticking) return true;
  sigset_t all, previous;
  sigfillset(&all);
  int error = pthread_sigmask(SIG_BLOCK, &all, &previous);
  if (error) return oti_error(rt, "cannot block ticker signals");
  error = pthread_create(&ts->ticker, NULL, ticker, rt);
  pthread_sigmask(SIG_SETMASK, &previous, NULL);
  if (error) return oti_error(rt, "cannot start thread ticker");
  ts->ticking = true;
#elif defined(OTIUM_HOST_TICKER)
  if (ts->ticking) return true;
  if (!ot_host_ticker(host_tick, rt)) return oti_error(rt, "cannot start thread ticker");
  ts->ticking = true;
#endif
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
  else ts->budget = POLL_SLICE;
}

/* The scheduler and the primordial thread's record, made on first use, so a
 * program without threads has none of this. The ticker starts with the
 * first spawn. */
static bool setup(ot_state* rt) {
  if (rt->threads) return true;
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
  ts->deadlock = ts->timeout = ts->exit_hook = OT_NIL;
  rt->threads = ts;
  primordial->object = primordial->entry = primordial->args = OT_NIL;
  primordial->wake_value = primordial->kill_reason = OT_NIL;
  primordial->watchdog = primordial->queue_object = OT_NIL;
  primordial->state = T_RUNNING;
  primordial->timer.sleeper = primordial;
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
  ot_value object = oti_alloc(rt, K_THREAD, 4, OTI_BYTES(oti_thread_obj, 4));
  if (!object) return false;
  as_thread(object)->name = as_thread(object)->data = OT_NIL;
  as_thread(object)->result = as_thread(object)->status = OT_NIL;
  as_thread(object)->thread = primordial;
  primordial->object = object;
  ot_value name = oti_name(rt, K_KEYWORD, ":main");
  if (!name) return false;
  as_thread(primordial->object)->name = name;
  if (!(ts->deadlock = oti_name(rt, K_KEYWORD, ":deadlock")) ||
      !(ts->timeout = oti_name(rt, K_KEYWORD, ":timeout")))
    return false;
  return true;
}

void oti_threads_destroy(ot_state* rt) {
  oti_threads* ts = rt->threads;
  if (!ts) return;
  ts->stop = true;
#ifdef OTI_TICKER
  if (ts->ticking) pthread_join(ts->ticker, NULL);
#elif defined(OTIUM_HOST_TICKER)
  if (ts->ticking) ot_host_ticker(NULL, NULL);
#endif
  for (size_t i = 0; i < ts->timer_count; i++) {
    oti_alarm* a = alarm_of(ts->timers[i]);
    if (a) discard_alarm(rt, a, false);
  }
  while (ts->free_alarms) {
    oti_alarm* next = ts->free_alarms->next_free;
    free(ts->free_alarms);
    ts->free_alarms = next;
  }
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
  for (size_t i = 0; i < ts->timer_count; i++) {
    oti_alarm* a = alarm_of(ts->timers[i]);
    if (a && a->thread && !grow_exec_args(rt, &a->thread->exec.native, capacity)) return false;
  }
  return true;
}

/* --- Switching ------------------------------------------------------------ */

/* Whether the running thread can be switched out: C isn't waiting on Otium
 * code it called. */
static bool can_switch(ot_state* rt) {
  if (!rt->native_mode) return rt->vm_depth == 1 && rt->vm_driving;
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

/* Native code needs a stack to start on; the VM makes its own as it goes. */
static bool new_stack(ot_state* rt, oti_exec* x) {
#ifdef OTIUM_NATIVE
  if (rt->native_mode) return oti_native_stack_new(rt, &x->native);
#endif
  (void)rt;
  (void)x;
  return true;
}

/* Give t a stack and put it with the live threads, ready to run. */
static bool start_thread(ot_state* rt, oti_thread* t) {
  oti_threads* ts = rt->threads;
  if (!oti_grow(rt, (void**)&ts->all, &ts->capacity, ts->count + 1, sizeof(oti_thread*)) ||
      !new_stack(rt, &t->exec))
    return false;
  ts->all[ts->count++] = t;
  t->state = T_RUNNABLE;
  queue_add(&ts->run, t);
  return true;
}

/* Do what a due alarm is for. Out of host memory, the main thread raises. */
static void ring(ot_state* rt, oti_alarm* a) {
  oti_threads* ts = rt->threads;
  bool ok = true;
  if (a->thread) {
    ok = start_thread(rt, a->thread);
    if (ok) a->thread = NULL;
  } else {
    oti_thread* target = as_thread(a->target)->thread;
    if (target) {
      ok = push_interrupt(rt, target, a->thunk);
      if (ok) wake(rt, target, OT_NIL);
    }
  }
  free_alarm(rt, a);
  if (ok) return;
  oti_clear_error(rt);
  ts->poll_error = ENOMEM;
  wake(rt, ts->primordial, OT_NIL);
}

/* Wake threads whose deadline has passed, with :timeout, and ring alarms. */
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
  while (ts->timer_count && ts->timers[0]->deadline <= t) {
    oti_timer* due = ts->timers[0];
    oti_alarm* a = alarm_of(due);
    if (a) ring(rt, a);
    else wake(rt, due->sleeper, timeout);
  }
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

/* What to do next: the scheduler's own steps, then the ways to go on with
 * the thread it settled on. */
typedef enum {
  GO_SCHEDULE,
  GO_ENTER,
  GO_FINISH,
  GO_BEGIN,
  GO_REDISPATCH,
  GO_RETURN,
  GO_RAISE
} oti_go;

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
  x->native.args = malloc((capacity ? capacity : 1) * sizeof(ot_value));
  x->params = rt->param_count ? malloc(2 * rt->param_count * sizeof(ot_value)) : NULL;
  if (!x->native.args || (rt->param_count && !x->params))
    return oti_error(rt, "out of host memory");
  for (size_t i = 0; i < capacity; i++) x->native.args[i] = OT_NIL;
  x->native.args_capacity = capacity;
  if (rt->param_count) memcpy(x->params, rt->params, 2 * rt->param_count * sizeof(ot_value));
  x->param_count = x->param_capacity = rt->param_count;
  return true;
}

/* Put t's entry and arguments where the engine starts them from. */
static bool place_entry(ot_state* rt, oti_thread* t) {
  size_t argc = 0;
  for (ot_value p = t->args; oti_kind(p, K_PAIR); p = oti_cdr(p)) argc++;
  ot_value* to;
#ifdef OTIUM_NATIVE
  if (rt->native_mode) {
    if (!oti_native_args(rt, argc)) return false;
    rt->native.callee = t->entry;
    rt->native.argc = argc;
    to = rt->native.args;
    /* As oti_native_invoke counts entries for try and cleanup records. */
    rt->frame_count = 1;
  } else
#endif
  {
    if (!oti_stack(rt, argc + 1)) return false;
    rt->stack[0] = t->entry;
    rt->sp = argc + 1;
    to = rt->stack + 1;
  }
  for (ot_value p = t->args; oti_kind(p, K_PAIR); p = oti_cdr(p)) *to++ = oti_car(p);
  t->entry = t->args = OT_NIL;
  return true;
}

static bool start_interruption(ot_state* rt, oti_thread* t) {
  oti_interruption* saved = calloc(1, sizeof(*saved));
  oti_exec fresh = {0};
  if (!saved) return oti_error(rt, "out of host memory");
  if (!new_stack(rt, &fresh)) {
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
static oti_go enter(ot_state* rt, oti_thread* t) {
  if (interrupt_ready(t) && !rt->atomic && !t->kill_pending && !rt->exit_pending) {
    if (!start_interruption(rt, t)) {
      oti_ports_abandon(rt, t->object);
      return t->resume == R_BEGIN ? GO_FINISH : GO_RAISE;
    }
  }
  if (t->resume == R_BEGIN) {
    if (t->kill_pending) {
      rt->interrupted = true;
      return GO_FINISH;
    }
    if (!place_entry(rt, t)) return GO_FINISH;
    t->resume = R_RETURN;
    return GO_BEGIN;
  }
  /* The checks can run Otium code, whose calls go through native.callee and
   * native.args, so a parked call waits on the value stack meanwhile. */
  size_t base = rt->sp, argc = rt->native.args_live;
  bool parked = rt->native_mode && t->resume == R_REDISPATCH && oti_stack(rt, base + argc + 1);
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
    return GO_RAISE;
  }
  if (t->resume == R_REDISPATCH) {
    t->woken = true;
    return GO_REDISPATCH;
  }
  return GO_RETURN;
}

/* Run something else: the running thread has been queued to run again,
 * parked, or (current NULL) finished. Sleeps when only timers can make
 * progress. With nothing runnable and nothing timed, the primordial thread,
 * which is then waiting, wakes with :deadlock. */
static oti_thread* schedule(ot_state* rt) {
  oti_threads* ts = rt->threads;
  if (ts->current) {
#ifdef OTIUM_NATIVE
    if (rt->native_mode) oti_native_stack_trim(rt, &rt->native);
#endif
    ts->current->exec = rt->exec;
  }
  for (;;) {
    expire(rt);
    /* The test scheduler counts switches, not time, so a seed always polls at
     * the same ones. Polling at each took most of a run with short slices. */
    if (!ts->fd_waiters || !ts->run.head ||
        (ts->test ? ++ts->unpolled >= 64 : now(NULL) - ts->last_poll >= 1000000u)) {
      ts->unpolled = 0;
      poll_fds(rt, 0);
    }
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
      if (counts_polls(ts)) __atomic_store_n(&rt->poll_limit, UINTPTR_MAX, __ATOMIC_RELAXED);
      /* Limits are the runtime's, and may have changed since it last ran. */
      if (rt->frame_capacity > rt->frame_limit) rt->frame_capacity = rt->frame_limit;
      rt->stack_room = rt->stack_capacity < rt->stack_limit ? rt->stack_capacity : rt->stack_limit;
      return next;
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

static oti_go finish(ot_state* rt, ot_value result);

/* Take the scheduler's steps from go until there's a thread to go on with. */
static oti_go settle(ot_state* rt, oti_go go, ot_value result) {
  /* Only the thread that was running has a result. */
  if (go == GO_FINISH) go = finish(rt, result);
  for (;;) switch (go) {
      case GO_SCHEDULE:
        schedule(rt);
        go = GO_ENTER;
        break;
      case GO_ENTER: go = enter(rt, rt->threads->current); break;
      case GO_FINISH: go = finish(rt, 0); break;
      default: return go;
    }
}

#ifdef OTIUM_NATIVE
/* Native code: jump into the thread, leaving this C stack behind. */
static _Noreturn void jump(ot_state* rt, oti_go go, ot_value result) {
  switch (settle(rt, go, result)) {
    case GO_BEGIN:
      oti_native_resume(rt, rt->native.stack_top, (uintptr_t)oti_thread_begin,
                        oti_native_entry_of(rt, rt->native.callee));
    case GO_REDISPATCH:
      /* Nothing collects between here and dispatch copying them. */
      rt->native.args_live = 0;
      oti_native_resume(rt, rt->native.sp, oti_native_redispatch(rt), 0);
    case GO_RETURN: oti_native_resume(rt, rt->native_c_sp, (uintptr_t)oti_c_resume, OT_NIL);
    default: oti_native_raise(rt);
  }
}

_Noreturn void oti_thread_wait(ot_state* rt) {
  rt->threads->current->resume = R_REDISPATCH;
  rt->native.args_live = rt->native.argc;
  jump(rt, GO_SCHEDULE, 0);
}

_Noreturn void oti_thread_yield(ot_state* rt) { jump(rt, GO_SCHEDULE, 0); }

/* A thread's run ended with result, or 0 after it failed or was killed.
 * Called on the C stack, by oti_thread_end. */
_Noreturn void oti_thread_finished(ot_state* rt, ot_value result) { jump(rt, GO_FINISH, result); }
#endif

/* The VM: oti_drive carries on with whatever rt->exec holds afterwards. */
static void go_on(ot_state* rt, oti_go go, ot_value result) {
  switch (settle(rt, go, result)) {
    case GO_BEGIN: oti_apply(rt, 0, rt->sp - 1, false); break;
    case GO_REDISPATCH: oti_vm_redispatch(rt); break;
    default: break;
  }
}

void oti_thread_vm_switch(ot_state* rt, oti_vm_event event) {
  if (event == VM_PARKED) rt->threads->current->resume = R_REDISPATCH;
  go_on(rt, GO_SCHEDULE, 0);
}

void oti_thread_vm_finished(ot_state* rt, ot_value result) { go_on(rt, GO_FINISH, result); }

bool oti_thread_home(const ot_state* rt) {
  const oti_threads* ts = rt->threads;
  return !ts || (ts->current == ts->primordial && !ts->current->interruptions);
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
    queue_add(q, me);
  }
  if (deadline && !add_timer(rt, &me->timer, deadline)) {
    if (q) unlink_from(q, me);
    me->queue = NULL;
    me->queue_object = OT_NIL;
    me->state = T_RUNNING;
    return 0;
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

/* Yield when the ticker or the test scheduler's slice says so and the thread
 * can be switched. */
bool oti_thread_poll(ot_state* rt) {
  oti_threads* ts = rt->threads;
  if (counts_polls(ts)) {
    /* Every poll counts; keep the limit tripped so the next one does too. */
    __atomic_store_n(&rt->poll_limit, UINTPTR_MAX, __ATOMIC_RELAXED);
    if (ts->budget && --ts->budget) return false;
    ts->preempt = 1;
  }
  if (!ts->preempt || rt->atomic || !can_switch(rt)) return false;
  ts->preempt = 0;
  if (!ts->run.head && !ts->timer_count && !ts->fd_waiters && !ts->current->watchdog_at &&
      !interrupt_ready(ts->current))
    return false;
  oti_thread* me = ts->current;
  me->state = T_RUNNABLE;
  queue_add(&ts->run, me);
  me->resume = R_RETURN;
  return true;
}

/* --- Starting and finishing threads -------------------------------------- */

static void run_exit_hook(ot_state* rt, oti_thread* me);

/* The running thread's run ended with result, or 0 after it failed or was
 * killed, which may be before it started. */
static oti_go finish(ot_state* rt, ot_value result) {
  oti_threads* ts = rt->threads;
  oti_thread* me = ts->current;
again:
  if (me->interruptions) {
    oti_interruption* saved = me->interruptions;
    oti_pending pending;
    oti_take_pending(rt, &pending);
    oti_exec_free(rt, &rt->exec);
    rt->exec = saved->exec;
    me->resume = saved->resume;
    me->entry = saved->entry;
    me->args = saved->args;
    me->wake_value = saved->wake_value;
    me->saved_atomic = saved->saved_atomic;
    me->woken = saved->woken;
    me->interruptions = saved->previous;
    free(saved);
    __atomic_store_n(&rt->poll_limit, UINTPTR_MAX, __ATOMIC_RELAXED);
    if (!result) {
      oti_restore_pending(rt, &pending);
      oti_ports_abandon(rt, me->object);
      if (me->resume == R_BEGIN) goto again;
      rt->native.args_live = 0;
      return GO_RAISE;
    }
    oti_release_error(&pending.error);
    return GO_ENTER;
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
  ot_value status = oti_name(rt, K_KEYWORD, state_name(me->state));
  as_thread(me->object)->status = status;
  as_thread(me->object)->thread = NULL;
  while (me->joiners.head) wake(rt, me->joiners.head, OT_TRUE);
  run_exit_hook(rt, me);
  as_thread(me->object)->data = OT_NIL;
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
  return GO_SCHEDULE;
}

/* Call the exit hook, if Otium set one, with a thread that ended holding
 * Otium state, such as monitors to notify. It runs on the ending thread with
 * its status final, after its error has been reported, and can't wait: no
 * C frame here can be switched out. A pending exit waits for it. */
static void run_exit_hook(ot_state* rt, oti_thread* me) {
  oti_threads* ts = rt->threads;
  if (ts->exit_hook == OT_NIL || as_thread(me->object)->data == OT_NIL) return;
  bool exiting = rt->exit_pending;
  /* What ended the thread is recorded in its object; the exec goes next. */
  oti_clear_pending(rt);
  rt->atomic = 0;
  ot_value args = oti_cons(rt, me->object, OT_EMPTY);
  if (args) oti_call_list(rt, rt->threads->exit_hook, args);
  oti_clear_pending(rt);
  rt->exit_pending = exiting;
}

/* A thread that hasn't started, with the running one's parameter bindings and
 * namespace. Nothing holds its object yet: give it to start_thread or an
 * alarm before allocating. NULL after recording an error. */
static oti_thread* make_thread(ot_state* rt) {
  ot_value object = oti_alloc(rt, K_THREAD, 4, OTI_BYTES(oti_thread_obj, 4));
  if (!object) return NULL;
  as_thread(object)->name = as_thread(object)->data = OT_NIL;
  as_thread(object)->result = as_thread(object)->status = OT_NIL;
  as_thread(object)->thread = NULL;
  oti_thread* t = calloc(1, sizeof(*t));
  if (!t) {
    oti_error(rt, "out of host memory");
    return NULL;
  }
  t->entry = t->wake_value = t->kill_reason = t->watchdog = t->queue_object = OT_NIL;
  t->args = OT_EMPTY;
  t->resume = R_BEGIN;
  t->state = T_WAITING;
  t->timer.sleeper = t;
  t->object = object;
  as_thread(object)->thread = t;
  if (exec_init(rt, &t->exec)) return t;
  as_thread(object)->thread = NULL;
  oti_exec_free(rt, &t->exec);
  free_thread(t);
  return NULL;
}

/* (%spawn name f args): start a thread running (apply f args). */
BUILTIN(spawn_builtin) {
  if (!setup(rt)) return 0;
  if (!oti_procedure(rt->stack[first + 1])) {
    oti_type_error(rt, "spawn", "a function", rt->stack[first + 1]);
    return 0;
  }
  if (!start_ticker(rt)) return 0;
  oti_thread* t = make_thread(rt);
  if (!t) return 0;
  as_thread(t->object)->name = rt->stack[first];
  t->entry = rt->stack[first + 1];
  t->args = rt->stack[first + 2];
  if (!start_thread(rt, t)) {
    as_thread(t->object)->thread = NULL;
    oti_exec_free(rt, &t->exec);
    free_thread(t);
    return 0;
  }
  return t->object;
}

static ot_value thread_value(ot_state* rt, ot_value v, const char* who) {
  if (oti_kind(v, K_THREAD)) return v;
  oti_type_error(rt, who, "a thread", v);
  return 0;
}

BUILTIN(self_builtin) {
  if (!setup(rt)) return 0;
  return rt->threads->current->object;
}

BUILTIN(yield_builtin) {
  oti_threads* ts = rt->threads;
  if (!ts || retried(rt, NULL)) return OT_NIL;
  if (!can_switch(rt) || rt->atomic || (!ts->run.head && !ts->timer_count && !ts->fd_waiters))
    return OT_NIL;
  ts->current->state = T_RUNNABLE;
  queue_add(&ts->run, ts->current);
  return OTI_PARKED;
}

/* (%sleep deadline): park until then. Where a thread can't be switched,
 * such as while a module loads, the whole process waits. */
BUILTIN(sleep_builtin) {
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
BUILTIN(wait_fds_builtin) {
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
  size_t base = rt->sp;
  for (size_t i = 0; i < n; i++) {
    short r = me->fds[i].revents;
    if (!r) continue;
    intptr_t e =
        (r & POLLIN ? 1 : 0) | (r & POLLOUT ? 2 : 0) | (r & (POLLERR | POLLHUP | POLLNVAL) ? 4 : 0);
    oti_push(rt, ot_int(me->fds[i].fd));
    oti_push(rt, ot_int(e));
  }
  return oti_pop_array(rt, base);
}

/* (%thread-join t deadline): #t once t has finished, :timeout when the
 * deadline passes first. */
BUILTIN(join_builtin) {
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

BUILTIN(status_builtin) {
  ot_value v = thread_value(rt, rt->stack[first], "thread/status");
  if (!v) return 0;
  oti_thread* t = as_thread(v)->thread;
  return t ? oti_name(rt, K_KEYWORD, state_name(t->state)) : as_thread(v)->status;
}

BUILTIN(result_builtin) {
  ot_value v = thread_value(rt, rt->stack[first], "thread");
  return v ? as_thread(v)->result : 0;
}

ot_value oti_thread_name(ot_value thread) { return as_thread(thread)->name; }

BUILTIN(name_builtin) {
  ot_value v = thread_value(rt, rt->stack[first], "thread");
  return v ? as_thread(v)->name : 0;
}

/* Live threads, as an array; with daemons? #f, those join-all waits for:
 * all but daemons and the caller. */
BUILTIN(threads_builtin) {
  bool all = oti_truth(rt->stack[first]);
  if (!setup(rt)) return 0;
  oti_threads* ts = rt->threads;
  size_t base = rt->sp;
  for (size_t i = 0; i < ts->count; i++)
    if (all || (!ts->all[i]->daemon && ts->all[i] != ts->current)) oti_push(rt, ts->all[i]->object);
  return oti_pop_array(rt, base);
}

BUILTIN(daemon_builtin) {
  ot_value v = thread_value(rt, rt->stack[first], "thread/daemon!");
  if (!v) return 0;
  if (as_thread(v)->thread) as_thread(v)->thread->daemon = true;
  return v;
}

/* (%thread-kill t reason): make t unwind, running its cleanups; try can't
 * catch it. Killing yourself unwinds at once. */
BUILTIN(kill_builtin) {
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
BUILTIN(interrupt_builtin) {
  ot_value v = thread_value(rt, rt->stack[first], "thread/interrupt!");
  if (!v) return 0;
  oti_thread* t = as_thread(v)->thread;
  if (!t || !rt->threads) return OT_FALSE;
  if (t == rt->threads->current) {
    if (retried(rt, NULL)) return OT_TRUE;
    if (!can_switch(rt) || rt->atomic)
      return oti_call_list(rt, rt->stack[first + 1], OT_EMPTY) ? OT_TRUE : 0;
    if (!push_interrupt(rt, t, rt->stack[first + 1])) return 0;
    t->state = T_RUNNABLE;
    queue_add(&rt->threads->run, t);
    return OTI_PARKED;
  }
  if (!push_interrupt(rt, t, rt->stack[first + 1])) return 0;
  wake(rt, t, OT_NIL);
  return OT_TRUE;
}

/* (%timer-start deadline f t): at deadline, interrupt thread t with f as
 * %thread-interrupt does, or when t is nil, start a thread running (f) with
 * the parameter bindings and namespace of now. Returns a timer. */
BUILTIN(timer_start_builtin) {
  uint64_t deadline = 0;
  if (!setup(rt) || !deadline_arg(rt, "%timer-start", rt->stack[first], &deadline)) return 0;
  if (!deadline)
    return oti_fail_type(rt, "%timer-start", "a deadline from %thread-deadline", rt->stack[first]);
  if (!oti_procedure(rt->stack[first + 1]))
    return oti_fail_type(rt, "%timer-start", "a function", rt->stack[first + 1]);
  bool starts = rt->stack[first + 2] == OT_NIL;
  if (!starts && !thread_value(rt, rt->stack[first + 2], "%timer-start")) return 0;
  if (!start_ticker(rt)) return 0;
  oti_alarm* a = alloc_alarm(rt->threads);
  if (!a) return oti_fail(rt, "out of host memory");
  a->object = a->target = a->thunk = OT_NIL;
  if (starts && !(a->thread = make_thread(rt))) {
    free(a);
    return 0;
  }
  if (starts) a->thread->entry = rt->stack[first + 1];
  else {
    a->thunk = rt->stack[first + 1];
    a->target = rt->stack[first + 2];
  }
  /* In the heap it is a root, so allocating is safe. */
  if (!add_timer(rt, &a->timer, deadline)) {
    free_alarm(rt, a);
    return 0;
  }
  ot_value object = oti_alloc(rt, K_TIMER, 0, OTI_BYTES(oti_timer_obj, 0));
  if (!object) {
    free_alarm(rt, a);
    return 0;
  }
  OTI_CAST(oti_timer_obj, K_TIMER, object)->alarm = a;
  a->object = object;
  return object;
}

/* (%timer-cancel timer): #t, or #f when it was already due or cancelled. */
BUILTIN(timer_cancel_builtin) {
  ot_value v = rt->stack[first];
  if (!oti_kind(v, K_TIMER)) return oti_fail_type(rt, "thread/cancel!", "a timer", v);
  oti_alarm* a = OTI_CAST(oti_timer_obj, K_TIMER, v)->alarm;
  if (!a) return OT_FALSE;
  free_alarm(rt, a);
  return OT_TRUE;
}

/* Absolute monotonic milliseconds, matching dev/%clock. A deadline belongs
 * to its target thread and fires once; zero disables it, -1 queries it. */
BUILTIN(watchdog_builtin) {
  if (!oti_is_integer(rt->stack[first]))
    return oti_fail_type(rt, "%thread-watchdog", "a deadline in milliseconds", rt->stack[first]);
  if (!setup(rt)) return 0;
  oti_thread* me = rt->threads->current;
  int64_t ms = oti_integer_value(rt->stack[first]);
  if (ms == -1) return oti_integer(rt, (int64_t)(me->watchdog_at / 1000000u));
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

/* (%thread-data t) is t's Otium state, nil once t has ended, and
 * (%thread-data) the running thread's. (%thread-data t v) sets it, unless t
 * has ended: then it returns #f. */
BUILTIN(data_builtin) {
  if (!count) return setup(rt) ? as_thread(rt->threads->current->object)->data : 0;
  ot_value v = thread_value(rt, rt->stack[first], "thread");
  if (!v) return 0;
  if (count == 1) return as_thread(v)->data;
  if (!as_thread(v)->thread) return OT_FALSE;
  as_thread(v)->data = rt->stack[first + 1];
  return OT_TRUE;
}

/* (%thread-exit-hook f): call (f t) as each thread t that has Otium state
 * ends. */
BUILTIN(exit_hook_builtin) {
  if (!setup(rt)) return 0;
  rt->threads->exit_hook = rt->stack[first];
  return OT_NIL;
}

ot_value oti_thread_make_waitq(ot_state* rt) {
  if (!setup(rt)) return 0;
  ot_value v = oti_alloc(rt, K_WAITQ, 0, OTI_BYTES(oti_waitq_obj, 0));
  if (!v) return 0;
  oti_heap_pin(v);
  OTI_CAST(oti_waitq_obj, K_WAITQ, v)->queue = (oti_waitq){0};
  return v;
}

BUILTIN(make_waitq_builtin) { return oti_thread_make_waitq(rt); }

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

/* (%park q deadline [hold]): wait on q, returning what woke it: the waker's
 * value, :timeout, or nil for an interrupt. An atomic section is released
 * while waiting and taken again after, which makes check-then-park safe.
 * With hold, it isn't: inside one, only the deadline can end the wait. */
BUILTIN(park_builtin) {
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
  if (deadline && now(rt->threads) >= deadline) return rt->threads->timeout;
  /* Released before waiting, so wait_on allows it. */
  size_t atomic = rt->atomic;
  if (count < 3 || !oti_truth(rt->stack[first + 2])) rt->atomic = 0;
  ot_value result = wait_on(rt, q, rt->stack[first], deadline);
  if (result == OTI_PARKED) me->saved_atomic = atomic;
  else rt->atomic = atomic;
  return result;
}

BUILTIN(wake_one_builtin) {
  oti_waitq* q = waitq_arg(rt, rt->stack[first]);
  if (!q) return 0;
  if (!q->head) return OT_FALSE;
  wake(rt, q->head, OT_TRUE);
  return OT_TRUE;
}

BUILTIN(wake_all_builtin) {
  oti_waitq* q = waitq_arg(rt, rt->stack[first]);
  if (!q) return 0;
  while (q->head) wake(rt, q->head, OT_TRUE);
  return OT_NIL;
}

/* (%atomic #t) enters a section no other thread preempts; (%atomic #f)
 * leaves it. Either returns the depth before. */
BUILTIN(atomic_builtin) {
  size_t depth = rt->atomic;
  if (rt->stack[first] == OT_TRUE) rt->atomic++;
  else if (rt->atomic) rt->atomic--;
  return ot_int((intptr_t)depth);
}

/* (%thread-deadline seconds): an absolute deadline for the waiting
 * builtins, or nil. Virtual under the test scheduler, so it sets that up. */
BUILTIN(deadline_builtin) {
  if (!setup(rt)) return 0;
  uint64_t deadline = 0;
  if (!deadline_after(rt, "%thread-deadline", rt->stack[first], &deadline)) return 0;
  return deadline ? oti_integer(rt, (int64_t)deadline) : OT_NIL;
}

/* Seconds on the scheduler's clock, virtual under the test scheduler. */
BUILTIN(clock_builtin) { return oti_float(rt, (double)now(rt->threads) / 1e9); }

/* (%thread-idle-ms): how long the running thread may block outside the
 * scheduler, as a UI loop does waiting for events, before another thread
 * needs to run. 0 when one is runnable, the milliseconds to the next timer or
 * watchdog, or nil when nothing is due. */
BUILTIN(idle_ms_builtin) {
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
BUILTIN(waiting_builtin) {
  ot_value v = thread_value(rt, rt->stack[first], "thread/waiting-on");
  if (!v) return 0;
  oti_thread* t = as_thread(v)->thread;
  if (!t || !rt->threads || t->state != T_WAITING) return OT_NIL;
  size_t base = rt->sp;
  const char* kind = ":sleep";
  ot_value target = OT_NIL;
  if (t->fd_waiting) {
    kind = ":io";
    for (size_t i = 0; i < t->fd_count; i++) oti_push(rt, ot_int(t->fds[i].fd));
    target = oti_pop_array(rt, base);
  } else if (t->queue && t->queue_object == OT_NIL) {
    /* Only a thread's joiners queue has no object. */
    kind = ":join";
    target = ((oti_thread*)((char*)t->queue - offsetof(oti_thread, joiners)))->object;
  } else if (t->queue) {
    kind = ":wait-queue";
    target = t->queue_object;
  }
  oti_push(rt, target);
  oti_push(rt, t->timer.active ? oti_float(rt, (double)t->timer.deadline / 1e9) : OT_NIL);
  oti_push(rt, oti_name(rt, K_KEYWORD, kind));
  if (oti_failed(rt)) return 0;
  /* [kind target until] */
  ot_value name = rt->stack[base + 2];
  rt->stack[base + 2] = rt->stack[base + 1];
  rt->stack[base + 1] = rt->stack[base];
  rt->stack[base] = name;
  return oti_pop_array(rt, base);
}

const oti_builtin_def oti_thread_builtins[] = {
    {"%spawn", 3, 3, spawn_builtin},
    {"%self", 0, 0, self_builtin},
    {"%yield", 0, 0, yield_builtin},
    {"%sleep", 1, 1, sleep_builtin},
    {"%thread-join", 2, 2, join_builtin},
    {"%thread-status", 1, 1, status_builtin},
    {"%thread-result", 1, 1, result_builtin},
    {"%thread-name", 1, 1, name_builtin},
    {"%threads", 1, 1, threads_builtin},
    {"%thread-daemon", 1, 1, daemon_builtin},
    {"%thread-kill", 2, 2, kill_builtin},
    {"%make-waitq", 0, 0, make_waitq_builtin},
    {"%park", 2, 3, park_builtin},
    {"%wake-one", 1, 1, wake_one_builtin},
    {"%wake-all", 1, 1, wake_all_builtin},
    {"%atomic", 1, 1, atomic_builtin},
    {"otium.thread/%thread-data", 0, 2, data_builtin},
    {"otium.thread/%thread-exit-hook", 1, 1, exit_hook_builtin},
    {"%thread-deadline", 1, 1, deadline_builtin},
    {"%scheduler-clock", 0, 0, clock_builtin},
    {"%thread-interrupt", 2, 2, interrupt_builtin},
    {"%timer-start", 3, 3, timer_start_builtin},
    {"%timer-cancel", 1, 1, timer_cancel_builtin},
    {"%thread-watchdog", 2, 2, watchdog_builtin},
    {"%wait-fds", 2, 2, wait_fds_builtin},
    {"%thread-idle-ms", 0, 0, idle_ms_builtin},
    {"%thread-waiting", 1, 1, waiting_builtin},
    {0},
};
