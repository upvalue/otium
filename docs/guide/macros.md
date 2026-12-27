# ✨ Macros

When you call a function, Otium evaluates every argument before the function
runs. That means a function cannot decide whether an argument expression runs at
all, and it cannot introduce a new binding in the caller's scope. A macro works
one step earlier: it receives the unevaluated argument code as data (lists,
symbols, strings, numbers) and returns new code that replaces the call before
compilation.

Write a function unless you need to control whether arguments evaluate or to
introduce new syntax or bindings. Functions are ordinary values you can pass to
`map` or `apply`, and redefining a function updates existing callers right away.

## A first macro

Suppose you are keeping a workshop log and want a form that runs its body only
when logging is turned on. A function cannot do this because its arguments would
run before the function checked the flag. A macro defined with
[`defmacro`](/reference/otium.core/#defmacro) can wrap the body in a `when` form
instead:

```otium
(def logging? #f)
(def entries [])

(defmacro when-logging (& body)
  #`(when logging?
      ,@body))

(when-logging
  (push! entries "cut mortise"))
entries
;; => []

(set! logging? #t)
(when-logging
  (push! entries "cut mortise"))
entries
;; => ["cut mortise"]
```

When `logging?` is `#f`, the `push!` expression never runs. The `& body` rest
parameter collects every form after `when-logging` into a list of unevaluated
expressions.

Use [`macroexpand-1`](/reference/otium.core/#macroexpand-1) to see what a macro
call turns into after one expansion step:

```otium
(macroexpand-1 '(when-logging (push! entries "cut mortise")))
;; => (otium.core/when user/logging? (push! entries "cut mortise"))
```

Notice that `when` became `otium.core/when` and `logging?` became
`user/logging?`, while the caller's `(push! entries "cut mortise")` stayed
untouched. `macroexpand-1` stops after expanding the outer call once; use
[`macroexpand`](/reference/otium.core/#macroexpand) to keep expanding the head
until it is no longer a macro.

## Templates and namespaces

Macro templates are written with ``#` ``
([`syntax-quote`](/reference/otium.core/#syntax-quote)). Inside a ``#` ``
template:

- `,expr` evaluates `expr` at expansion time and inserts the resulting piece of
  code.
- `,@expr` evaluates `expr`, which must return a list, and splices its elements
  into the enclosing list.
- Any other non-core symbol is qualified with the namespace where the template
  is written. Core special forms (`if`, `let`, `fn`, `begin`) and their markers
  (`else`, `catch`, `&`) stay bare, and quoted data stays bare.

This differs from two other Lisp traditions. Unlike Common Lisp's backquote,
``#` `` qualifies template names to the defining namespace instead of leaving
them bare, so callers cannot accidentally shadow them. Unlike Scheme's
`syntax-rules`, a macro body is ordinary Otium code rather than a pattern
language, so you can compute or inspect arguments with regular functions before
returning a template.

Qualifying names to the defining namespace means a macro works from any
namespace and can call private `def-` helpers. Put the workshop log in its own
namespace, `workshop.log`:

```otium
(ns workshop.log)

(def- logging? #t)
(def- entries [])

(def- (logging-on?)
  logging?)

(def- (record! label value)
  (push! entries [label value]))

(def (all-entries)
  entries)

(defmacro when-logging (& body)
  #`(when (logging-on?)
      ,@body))
```

Another namespace can require `workshop.log` and use `wlog/when-logging`, even
though `logging-on?` is private and even if the caller has local variables with
the same names:

```otium
(require workshop.log :as wlog)

(macroexpand-1 '(wlog/when-logging (println "planing oak")))
;; => (otium.core/when (workshop.log/logging-on?) (println "planing oak"))

(let ((logging-on? (fn () #f))
      (when (fn (test body) :wrong)))
  (wlog/when-logging :logged))
;; => :logged
```

The caller's local `logging-on?` and `when` have no effect on the expansion
because the template already resolved those names to `workshop.log/logging-on?`
and `otium.core/when`.

## Evaluating an argument once

Now add a macro `log-step` to `workshop.log` that records a step's label and
result, then returns that result. Putting `,expr` in the template twice causes a
classic macro bug:

```otium
;; Buggy: expr runs twice
(defmacro log-step (label expr)
  #`(begin
      (record! ,label ,expr)
      ,expr))
```

If `expr` has a side effect, it happens twice and the logged value can differ
from the returned value:

```otium
(def cuts 0)
(def (next-cut!)
  (set! cuts (+ cuts 1))
  cuts)

(wlog/log-step "rip board" (next-cut!))
;; => 2
cuts
;; => 2
(wlog/all-entries)
;; => [["rip board" 1]]
```

To evaluate `expr` once, bind it in a `let` using a name ending in `#`:

```otium
(defmacro log-step (label expr)
  #`(let ((result# ,expr))
      (record! ,label result#)
      result#))
```

Inside a ``#` `` template, every occurrence of `result#` is replaced by the same
fresh symbol generated by [`gensym`](/reference/otium.core/#gensym) each time
the template is evaluated:

```otium
(macroexpand-1 '(wlog/log-step "rip board" (next-cut!)))
;; => (let ((result#5 (next-cut!))) (workshop.log/record! "rip board" result#5) result#5)
```

With the fixed macro, `(next-cut!)` runs once, `cuts` advances by 1, and the
logged value matches the return value. Because each expansion gets a fresh
symbol that cannot match any name typed by the caller, a local variable named
`result` at the call site is safe:

```otium
(let ((result 10))
  (+ result (wlog/log-step "chamfer" (+ result 1))))
;; => 21
```

Writing a bare `result` instead of `result#` in a `let` binding inside ``#` ``
raises error [`E0113`](/reference/diagnostics/#E0113). Syntax-quote qualifies
`result` to `workshop.log/result`, and `let` rejects qualified binding names.
Where Scheme's `syntax-rules` hides local bindings automatically and Common Lisp
expects manual `gensym` calls, Otium uses `name#` for bindings inside one
template and leaves `gensym` for the rarer case where a fresh name must span
separate templates.

## Using the caller's name on purpose

Occasionally a macro is meant to refer to a binding in the caller's scope rather
than its own namespace. Because quoted symbols stay bare inside ``#` ``,
unquoting a quoted symbol with `,'name` inserts the bare symbol `name` into the
expansion.

For example, `note-here` appends to whatever `entries` binding is in scope at
the call site:

```otium
(defmacro note-here (entry)
  #`(push! ,'entries ,entry))
```

Expanding `note-here` qualifies `push!` as usual, while leaving `entries` bare
so it refers to the caller's local `entries`:

```otium
(macroexpand-1 '(wlog/note-here "cut mortise"))
;; => (otium.core/push! entries "cut mortise")

(let ((entries []))
  (wlog/note-here "cut mortise")
  (wlog/note-here "test fit")
  entries)
;; => ["cut mortise" "test fit"]
```

Use `,'name` sparingly and document the expected variable name, since the call
site now depends on it.

## Plain backquote is for data

Otium also has plain backquote `` ` ``
([`quasiquote`](/reference/otium.core/#quasiquote)). It supports `,` and `,@`,
but it leaves every symbol bare instead of qualifying names and does not treat
`name#` specially.

Use plain backquote when constructing data, such as a tagged entry for the log:

```otium
(def (make-entry step status)
  `(step ,step ,status))

(make-entry 'mortise :ok)
;; => (step mortise :ok)
```

Do not use plain backquote for macro templates. Bare names in a macro expansion
resolve in the caller's namespace, so private helpers fail to resolve and local
variables can shadow core functions.

## Reloading after changing a macro

Macros expand before compilation, so compiled functions contain the expanded
code rather than a call to the macro. If you edit and reload a macro in a
running program, existing callers keep their old expansion until you reload the
code that uses the macro too. See [Live programming](live-programming.md) for
how reloading works with namespaces and state.

<!-- generated from macros.md.spec sha256:70dc854e5899dcf8978819eaae5220ef6bf4200b93912c5d5153b7f488c34715 -->
