# ✨ Concurrency

A program that waits on a timer, a file, or a network reply should not have to
stop everything else while it waits. Otium solves this with green threads and
actors, both provided by [otium.thread](/reference/otium.thread/).

All Otium threads take turns on one native thread. Think of an alchemist with
one pair of hands and many cauldrons: while one potion simmers, they can tend
another, yet they still only chop herbs at one speed. Threads let your program
overlap waiting, not use more CPU cores.

A thread is an independent line of execution that shares memory with the rest of
the program. An actor is a thread that owns its own state and communicates
through messages in its mailbox. Because an actor is just a thread, the same
tools for starting, monitoring, and stopping threads work on actors too.

## Starting work and getting results

Load [otium.thread](/reference/otium.thread/) to start threads and wait for
them. [`spawn`](/reference/otium.thread/#spawn) starts a function in a new
thread and returns a thread value right away.
[`thread/join`](/reference/otium.thread/#join) waits until that thread finishes
and returns its result.

Here two cauldrons simmer at the same time:

```otium
(require otium.thread :as thread :refer (spawn sleep send receive))

(def (brew potion seconds)
  (sleep seconds)
  {:potion potion :ready #t})

(def tonic (spawn brew :tonic 0.04))
(def salve (spawn brew :salve 0.04))

(list (thread/join tonic) (thread/join salve))
;; => ({:potion :tonic :ready #t} {:potion :salve :ready #t})
```

Both calls to `brew` wait together, so the pair finishes in about four
hundredths of a second instead of eight.

## Taking turns and sharing values

Waiting parks only the thread that asked to wait. Calls to
[`sleep`](/reference/otium.thread/#sleep), `thread/join`,
[`receive`](/reference/otium.thread/#receive), lock waits, and reads or writes
on file, pipe, and socket ports all let other threads run while they wait. Otium
also preempts runnable threads at function calls and loops, so pure Otium code
cannot starve the rest of the program. Call
[`thread/yield`](/reference/otium.thread/#yield) when you want to give other
runnable threads a turn right away.

Some operations still stop every thread because they block the single native
thread. A blocking foreign call through [otium.ffi](/reference/otium.ffi/) or a
custom port callback holds up the whole process until it returns.

Because threads share memory and can switch between any two steps, updating a
shared table or array from multiple threads without coordination can lose
updates. Protect shared mutable values with a
[`thread/mutex`](/reference/otium.thread/#mutex) and
[`thread/with-lock`](/reference/otium.thread/#with-lock). `thread/with-lock`
holds the lock for its body and releases it even if an error unwinds the block.

```otium
(def ledger-lock (thread/mutex))
(def ledger {:brewed 0})

(def (record-brew potion seconds)
  (brew potion seconds)
  (thread/with-lock ledger-lock
    (put! ledger :brewed (+ (ledger :brewed) 1))))

(let ((a (spawn record-brew :tonic 0.02))
      (b (spawn record-brew :salve 0.02)))
  (thread/join a)
  (thread/join b)
  (ledger :brewed))
;; => 2
```

## Failures, timeouts, and stopping threads

An uncaught error ends only the thread that raised it, not the whole program.
The runtime prints the failure to standard error, and any thread that calls
`thread/join` on the failed thread receives a `thread-failed` condition. Test
for it with [`thread/failed?`](/reference/otium.thread/#failed?) and read the
original condition from `:reason`. See [Errors and recovery](errors.md) for how
conditions and `try` work.

```otium
(def (boil-over potion)
  (sleep 0.02)
  (error {:type 'boil-over :message (str potion " boiled over")}))

(def ruined (spawn boil-over :elixir))

(try
  (thread/join ruined)
  (catch (thread/failed? c)
    (condition-message (c :reason))))
;; => ":elixir boiled over"
```

If nobody joins a failed thread, the error is still printed to standard error,
and other threads keep running.

To put a time limit on work in the current thread, wrap it in
[`thread/with-timeout`](/reference/otium.thread/#with-timeout). If the limit
passes, Otium unwinds the body, runs its `defer`, `with`, and `thread/with-lock`
cleanups, and raises a timeout condition matched by
[`thread/timeout?`](/reference/otium.thread/#timeout?). The work stops, unless
it is stuck inside a blocking foreign call.

```otium
(try
  (thread/with-timeout 0.02
    (brew :draught 0.2))
  (catch (thread/timeout? _) :too-slow))
;; => :too-slow
```

Passing a timeout in seconds to `thread/join` does something different: it stops
waiting and raises a timeout condition, while leaving the joined thread running.
To stop the thread itself, call
[`thread/kill!`](/reference/otium.thread/#kill!). Killing a thread unwinds it,
runs its cleanups, and cannot be caught by `try`. Joining a killed thread
returns its kill reason (`:killed` by default).

```otium
(def slow (spawn brew :draught 0.2))

(try
  (thread/join slow 0.02)
  (catch (thread/timeout? _) (thread/status slow)))
;; => :waiting

(thread/kill! slow :abandoned)
(thread/join slow)
;; => :abandoned
```

[`thread/status`](/reference/otium.thread/#status) reports `:waiting` after the
timed `thread/join` because `slow` is still simmering. Only `thread/kill!` ends
it.

## Running work later or on a schedule

[`thread/after`](/reference/otium.thread/#after) calls a function in a new
thread once a delay in seconds has passed. It returns a timer right away. Pass
that timer to [`thread/cancel!`](/reference/otium.thread/#cancel!) to call it
off before it fires; `thread/cancel!` returns `#t` if it stopped the timer and
`#f` if the timer already fired or was already cancelled. Cancelling does not
stop a thread that has already started.

[`thread/every`](/reference/otium.thread/#every) calls a function repeatedly at
a fixed interval, starting after one interval, in a daemon thread. Calls never
overlap: if one run takes longer than the interval, the missed ticks are
skipped. It returns the thread, which you stop with `thread/kill!`.

```otium
(def alarm (thread/after 0.05 (fn () (boil-over :tonic))))
(thread/cancel! alarm)
;; => #t

(def stirs 0)
(def stirrer (thread/every 0.02 (fn () (set! stirs (+ stirs 1)))))
(sleep 0.07)
(thread/kill! stirrer)
(>= stirs 2)
;; => #t
```

## Running a group of threads together

When several brews belong to one recipe, you want all of them to finish before
moving on, and you do not want stray cauldrons left simmering if one boils over.
[`thread/group`](/reference/otium.thread/#group) creates a group for use with
`with`, and [`thread/spawn-in`](/reference/otium.thread/#spawn-in) starts
threads inside it. Leaving the `with` block waits for every thread in the group
to finish.

```otium
(def (make-recipe)
  (let ((results []))
    (with ((g (thread/group)))
      (thread/spawn-in g (fn () (push! results (brew :tonic 0.02))))
      (thread/spawn-in g (fn () (push! results (brew :salve 0.03)))))
    (length results)))

(make-recipe)
;; => 2
```

By default, threads in a group are linked. If any thread fails, the group kills
the remaining threads (running their cleanups), unwinds the `with` body, and
raises a condition carrying the first failure under `:reason`.

```otium
(def companion nil)

(try
  (with ((g (thread/group)))
    (set! companion (thread/spawn-in g brew :tonic 0.2))
    (thread/spawn-in g boil-over :elixir))
  (catch c
    (list (condition-message (c :reason)) (thread/status companion))))
;; => (":elixir boiled over" :killed)
```

If you want the other threads to finish despite a failure, create the group with
`(thread/group :independent)`. It lets the remaining threads run to completion
and raises the failure when the `with` block closes.

## Actors

Instead of sharing a table behind a lock, you can put one thread in charge of
the state and talk to it with messages. That thread is an actor.

Every thread has a mailbox. [`send`](/reference/otium.thread/#send) appends a
message to a thread's mailbox without waiting. `receive` scans the current
thread's mailbox and takes the first message that matches one of its clauses,
leaving unmatched messages in order for later. Clauses use the same patterns as
`match`; see [Pattern matching](matching.md).

For request and reply, [`thread/call`](/reference/otium.thread/#call) sends a
request and waits for the answer from a `(:call pattern body ...)` clause in the
actor's `receive`. The value of `body` is sent back to the caller.

Here `storeroom` is an actor that tracks herb counts, and `keeper` is the
running instance. Deliveries arrive with `send`, while taking or counting herbs
uses `thread/call`:

```otium
(def (storeroom stock)
  (receive
    ({:op :deliver :herb herb :n n}
      (put! stock herb (+ (get stock herb 0) n)))
    (:call {:op :take :herb herb :n n}
      (let ((have (get stock herb 0)))
        (when (< have n)
          (error {:type 'out-of-stock :message (str "not enough " herb)}))
        (put! stock herb (- have n))
        (- have n)))
    (:call {:op :count :herb herb}
      (get stock herb 0))
    (:fire
      (error "fire in the storeroom")))
  (storeroom stock))

(def keeper (spawn storeroom {:sage 5}))

(send keeper {:op :deliver :herb :sage :n 3})
(thread/call keeper {:op :take :herb :sage :n 2})
;; => 6

(thread/call keeper {:op :count :herb :sage})
;; => 6
```

Because only `keeper` touches `stock`, no lock is needed. The tail call
`(storeroom stock)` loops in constant stack space.

## When an actor fails

Actor failures come in two distinct kinds: a single request that raises an
error, and the actor thread itself ending.

An error raised inside a `(:call ...)` clause is sent back to the caller and
re-raised by `thread/call`. The actor stays alive with its state untouched and
continues handling messages.

```otium
(try
  (thread/call keeper {:op :take :herb :sage :n 20})
  (catch ((type-pred 'out-of-stock) c)
    (condition-message c)))
;; => "not enough :sage"

(thread/call keeper {:op :count :herb :sage})
;; => 6
```

An uncaught error outside a `(:call ...)` clause, a return from the loop, or
`thread/kill!` ends the actor. When that happens, any caller waiting in
`thread/call` (or calling the ended actor later) gets an `actor-exited`
condition matched by
[`thread/actor-exited?`](/reference/otium.thread/#actor-exited?), with
`:normal`, the kill reason, or the failure condition under `:reason`.

By default, `thread/call` waits up to 5 seconds for a reply. That default comes
from the [`thread/call-timeout`](/reference/otium.thread/#call-timeout) dynamic
param (see [Dynamic params](params.md)). You can pass a timeout in seconds as a
third argument to `thread/call`, or `nil` to wait without a limit. If no reply
arrives in time, `thread/call` raises a timeout condition and any late reply is
dropped.

To be notified whenever an actor ends, call
[`thread/monitor`](/reference/otium.thread/#monitor). It returns a reference and
sends `{:exit thread :ref ref :reason reason}` to your mailbox when the watched
thread ends, or right away if it has already ended. Call
[`thread/demonitor`](/reference/otium.thread/#demonitor) with that reference if
you no longer care.

```otium
(def watch (thread/monitor keeper))
(send keeper :fire)

(receive
  ({:exit _ :ref (== watch) :reason why}
    (condition-message why)))
;; => "fire in the storeroom"

(try
  (thread/call keeper {:op :count :herb :sage})
  (catch (thread/actor-exited? c)
    (condition-message (c :reason))))
;; => "fire in the storeroom"
```

## Which to reach for

Use `spawn` and `thread/join` for one-off background work that computes a result
and ends. Use `thread/group` when several tasks belong together and should
finish or fail as a unit. Use an actor when a piece of state lives across many
requests and you want one thread to serialize access to it without locks. Use
`thread/after` and `thread/every` for delayed or periodic tasks.

For the full list of thread, timer, and actor functions, including registered
names and delayed sends, see the [otium.thread
reference](/reference/otium.thread/).

<!-- generated from concurrency.md.spec sha256:0b1d931a3c3ce0860ca606dedc8bce0aa03416ec2d64e20209ab00823afcbdbd -->
