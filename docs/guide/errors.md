# ✨ Errors and recovery

A condition is a value, normally a table, that describes what went wrong.
Raising a condition stops normal evaluation and searches up the call stack for
code that wants to deal with it. If nothing handles it, the program exits and
prints an error report; see [Lint and diagnostics](lint.md) for how to read one.

Otium's condition system works like Common Lisp's rather than Scheme's `guard`.
You can unwind the stack and catch an error further up with
[`try`](/reference/otium.core/#try), or handle the condition before the stack
unwinds and recover right where the error happened with
[`handler-bind`](/reference/otium.core/#handler-bind) and
[`restart-case`](/reference/otium.core/#restart-case).

## Raising an error

Call [`error`](/reference/otium.core/#error) with a message string when
something cannot continue. Otium wraps the string in a condition table with
`:type` set to `'error` and `:message` set to your text.

```otium
(def (parse-crate label)
  (or (string->number label)
      (error (str "unreadable label: " label))))

(parse-crate "104") ; => 104
```

Passing `"???"` raises an error whose message is `"unreadable label: ???"`.

When callers need to tell one failure from another, or inspect the failing data
without parsing a message string, pass a table with `:type` and any extra keys
they might need:

```otium
(def (parse-crate label)
  (or (string->number label)
      (error {:type 'bad-label
              :message (str "unreadable label: " label)
              :label label})))
```

Any value can be passed to `error`, though a table with `:type` and `:message`
is the convention that Otium's own errors and condition helpers expect.

## Catching errors with try

`try` evaluates its body and checks each `catch` clause in order if a condition
unwinds out of it. A clause `(catch (predicate name) body ...)` runs when
`(predicate condition)` is truthy, binding the condition to `name`.

Use [`error?`](/reference/otium.core/#error?) to catch any condition table, and
[`condition-message`](/reference/otium.core/#condition-message) to read its
`:message` entry. A clause without a predicate, `(catch problem ...)`, catches
any raised value at all.

```otium
(try
  (parse-crate "???")
  (catch (error? problem)
    (condition-message problem)))
; => "unreadable label: ???"
```

To catch only one condition type, pass
[`type-pred`](/reference/otium.core/#type-pred) as the predicate. Because the
condition is a table, read extra keys like `:label` directly from it:

```otium
(try
  (parse-crate "???")
  (catch ((type-pred 'bad-label) problem)
    (str (condition-message problem) " (raw: " (problem :label) ")")))
; => "unreadable label: ??? (raw: ???)"
```

If none of the `catch` clauses match, the condition carries on to enclosing
`try` forms further up the call stack. Errors raised by Otium itself, such as a
missing file from [`read-file`](/reference/otium.core/#read-file), are condition
tables too and are caught the same way. Here, the inner `try` only catches
`'bad-label`, so `'file-error` passes through to the outer `try`, which inspects
it with [`condition-type`](/reference/otium.core/#condition-type) and
`condition-message`:

```otium
(def (load-shipment-file path)
  (let ((lines (string-split (read-file path) "\n")))
    (for ((line :in lines) (crates :collect (parse-crate line)))
      => crates)))

(try
  (try
    (load-shipment-file "missing.txt")
    (catch ((type-pred 'bad-label) problem)
      :bad-label))
  (catch ((type-pred 'file-error) problem)
    [(condition-type problem) (condition-message problem)]))
; => [file-error "No such file or directory"]
```

For more on opening and reading files, see [Files and I/O](io.md).

## Cleaning up

When an error unwinds the stack, expressions after the failing call never run.
Use [`with`](/reference/otium.core/#with) for resources that need to be closed,
and [`defer`](/reference/otium.core/#defer) for any other cleanup. Both run
whether the body returns normally or unwinds on an error.

`with` binds one or more resources in order and calls
[`close`](/reference/otium.core/#close) on each in reverse order when the body
exits. Ports opened with
[`open-input-file`](/reference/otium.core/#open-input-file) work with `with`
automatically:

```otium
(write-file "shipment.txt" "104\n208\n315")

(with ((port (open-input-file "shipment.txt")))
  (read-line port))
; => "104"
```

`defer` evaluates its first expression and returns that value, running its
remaining cleanup expressions on the way out even if the first expression raises
an error:

```otium
(write-file "shipment.txt" "104\n???\n315")

(def loading? #f)

(try
  (begin
    (set! loading? #t)
    (defer
      (load-shipment-file "shipment.txt")
      (set! loading? #f)))
  (catch ((type-pred 'bad-label) problem)
    [loading? (problem :label)]))
; => [#f "???"]
```

`loading?` is back to `#f` by the time the `catch` clause runs.

## Recovering where the error happened

By the time `try` catches an error, the stack has already unwound and every
local variable in progress is gone. If `load-shipment` reads a hundred crates
and hits one bad label halfway through, catching `'bad-label` outside
`load-shipment` loses the fifty crates already parsed and stops the rest from
being read.

To recover without unwinding the whole call, split the job in two:

- The code that hits the problem offers named recovery choices with
  `restart-case`. It knows how to continue locally, such as skipping one crate
  or substituting a number.
- The code further up chooses a policy with `handler-bind` and triggers a choice
  with [`invoke-restart`](/reference/otium.core/#invoke-restart).

`handler-bind` runs its handler before the stack unwinds. Calling
`invoke-restart` jumps straight to the matching clause of `restart-case`, whose
result becomes the return value of the `restart-case` expression.
`load-shipment` then moves on to the next label.

```otium
(def (parse-crate label)
  (or (string->number label)
      (restart-case
        (error {:type 'bad-label
                :message (str "unreadable label: " label)
                :label label})
        (skip-crate () nil)
        (use-crate (number) number))))

(def (load-shipment labels)
  (for ((label :in labels)
        (crates :collect (parse-crate label)))
    => (filter identity crates)))
```

Now the same `load-shipment` function supports different callers with different
policies:

```otium
(handler-bind (((type-pred 'bad-label)
                (fn (_problem) (invoke-restart 'skip-crate))))
  (load-shipment ["104" "???" "315"]))
; => (104 315)

(handler-bind (((type-pred 'bad-label)
                (fn (_problem) (invoke-restart 'use-crate 0))))
  (load-shipment ["104" "???" "315"]))
; => (104 0 315)
```

If a `handler-bind` handler returns normally without calling `invoke-restart`,
it declines the condition. Otium keeps checking outer handlers, and if none
invoke a restart, the condition unwinds to the nearest matching `try` as usual.

## Which to reach for

Use `try` most of the time. When an operation fails and the caller should stop
it, report the problem, or fall back to a whole alternative, unwinding with
`try` is simpler and keeps control flow obvious.

Reach for `restart-case` and `handler-bind` when a lower-level function holds
work in progress that should not be thrown away on a single failure, and
different callers want different recovery policies without threading options or
callbacks through every function in between.

For how errors behave across threads, see [Concurrency](concurrency.md).

<!-- generated from errors.md.spec sha256:7debdb19b43e7f1f2c528eab9632b296cb2ff04c8dd9199bf151ef861a51f9f5 -->
