# ✨ Live programming

Restarting a program throws away the state it has built up. When you are
tracking down a bug or tuning how something looks, that state is often what you
wanted to keep: collected data, an open connection, or a window scrolled to the
right spot. Otium lets you change code in a running process so you can adjust
behavior without starting over. This is most useful in interactive programs such
as a [User interface](../libraries/ui.md), where getting back to the same screen
takes time.

## Start a program with the development server

To work against a running program, start it with the development server enabled.
The examples below use a small weather station in `station.ot` that records a
reading every second and prints it.

```otium
(ns station
  (:require (otium.thread :as thread)))

(defonce readings [])

(def (take-reading)
  (let ((n (count readings)))
    {:temp (+ 20 (/ (modulo (* n 7) 10) 2.0))
     :humidity (+ 45 (modulo (* n 3) 20))}))

(def (format-reading r)
  (str (r :temp) " C"))

(def (step!)
  (let ((r (take-reading)))
    (push! readings r)
    (println (format-reading r))))

(def (run!)
  (while #t
    (step!)
    (thread/sleep 1)))

(defonce worker (thread/spawn run!))
```

Start the station and leave it running in one terminal:

```sh
./otium serve station.ot
```

`otium serve` loads `station.ot`, opens a local Unix socket for the development
server, and keeps the process alive while `worker` prints a temperature once a
second. The station uses [`spawn`](/reference/otium.thread/#spawn) and
[`sleep`](/reference/otium.thread/#sleep) from
[otium.thread](/reference/otium.thread/) so the background loop sleeps without
blocking the server. For a program that already has its own main loop, such as a
GUI window, pass `--dev` instead (`./otium --dev app.ot`).

## Inspect and change the running program

In another terminal, use `tools/otium-dev` to talk to the running station. Each
invocation sends one request and prints the answer. If you have more than one
server running, `tools/otium-dev ls` lists them and `--pid N` picks one.

Ask the station how many readings it has collected so far and inspect the latest
one:

```sh
tools/otium-dev eval --ns station '(count readings)'
tools/otium-dev eval --ns station '(last readings)'
```

Without `--ns`, expressions run in the `user` namespace, where you can still
reach the station by qualified name, such as `(count station/readings)`.

Now change how readings are printed. Edit `format-reading` in `station.ot` to
include humidity:

```otium
(def (format-reading r)
  (str (r :temp) " C, " (r :humidity) "% humidity"))
```

Load the edited file into the running process:

```sh
tools/otium-dev load station.ot
```

The very next line printed in the first terminal includes humidity, and
`readings` still holds every reading taken before the reload.

Keep real changes in your `.ot` files and load them. Use `eval` for questions,
inspections, and small experiments. If you define something only with `eval`, it
disappears the next time the program starts.

If you are working inside a REPL rather than through `tools/otium-dev`, reload a
module on your load path with [`require`](/reference/otium.core/#require) and
`:reload`:

```otium
(require station :reload)
```

## What a load updates

When a file is loaded again, every top-level form runs in order:

- [`def`](/reference/otium.core/#def) replaces the existing binding. Reloading
  `station.ot` gives `format-reading` its new function.
- [`defonce`](/reference/otium.core/#defonce) keeps the existing binding if it
  is already defined, skipping its initializer. That is why `readings` keeps its
  history and `worker` does not spawn a second background thread.

Existing callers see redefined functions automatically because a namespace
binding is looked up when it is called. `step!` calls `format-reading` by name
on each tick, so the next tick runs the new version without needing to restart
`worker` or redefine `step!`.

## What does not follow a reload

Two things keep running their old code after a reload: saved function values and
loops that are already executing.

If you store a function value directly in a variable, table, or callback slot,
that value points to the function object that existed at the time you saved it.
Redefining the name later does not change the saved value:

```otium
(def (check-heat r)
  (if (> (r :temp) 23) "warm" "ok"))

(def saved-callback check-heat)
(def live-callback (fn (r) (check-heat r)))

(def (check-heat r)
  (if (> (r :temp) 22) "hot" "ok"))

(saved-callback {:temp 23.5 :humidity 50}) ; => "warm"
(live-callback {:temp 23.5 :humidity 50})  ; => "hot"
```

When a retained callback should follow redefinitions, wrap it in a
[`fn`](/reference/otium.core/#fn) that calls the function by name. Each call
then looks up the current binding.

A loop that is already running behaves the same way. In `station.ot`, `worker`
is already inside `run!`. If you edit `run!` to sleep for 5 seconds instead of 1
and reload the file, the active `while` loop keeps sleeping for 1 second. Only
functions called on each iteration, like `step!` and `format-reading`, pick up
changes on the next pass.

## What a load leaves behind

Reloading a file evaluates what is currently in the file; it does not reset the
namespace first.

- **Deleted definitions stay defined.** If you remove a helper function from
  `station.ot` and load the file, the old binding remains in the `station`
  namespace until you restart the process. Code that still calls it will appear
  to work until the next fresh run.
- **Failed loads are not atomic.** If form 4 in a file raises an error, forms 1
  through 3 have already taken effect. Fix the error and load the file again.
- **Macros do not reexpand existing callers.** Redefining a macro updates future
  expansions, not functions that were already expanded with the old macro.
  Reload the files or definitions that use the macro after changing it; see
  [Macros](macros.md).

## Changing classes while instances exist

When you reload a [`defclass`](/reference/otium.core/#defclass) form, existing
instances migrate to the new slot layout on demand rather than breaking; see
[Records and classes](classes.md).

## When code is stuck or paused

The development server puts a 2-second watchdog on `eval` and `load` requests
(configurable with `--dev-watchdog=MS`, or `0` to disable). If a request runs
past the limit, the runtime pauses it and `tools/otium-dev` exits with status 4.

You can also pause a running program on purpose:

```sh
tools/otium-dev interrupt
```

While code is paused, the server still answers requests. You can check its state
and inspect namespace bindings (though not lexical locals inside the suspended
frame):

```sh
tools/otium-dev status
tools/otium-dev eval --ns station '(count readings)'
```

Once you see what happened, either let the paused code keep going or unwind it:

```sh
tools/otium-dev continue
tools/otium-dev abort
```

`continue` resumes the suspended frame with the code it was already running.
`abort` unwinds the paused evaluation with an error and leaves the rest of the
process alive.

<!-- generated from live-programming.md.spec sha256:7c17209a1647d47fbf7d835b0b6ed8414ac1e0aa39f8d3cbefbbdf73dea90ff8 -->
