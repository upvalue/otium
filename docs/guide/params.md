# ✨ Dynamic params

A function deep in a program often needs a setting like a currency symbol or a
language. Passing that setting as an argument forces every function along the
call chain to accept and forward it, even when those middle functions never use
it. Putting the setting in a global variable avoids the extra arguments, until
one part of the program needs a different value temporarily and forgets to
restore the old one, or exits early on an error.

Otium solves this with dynamically scoped settings called params. A param holds
a default value that any function can read, and any caller can override it for
the duration of a block of code. If you know Scheme, params work like
`make-parameter` and `parameterize`: you read a param by calling it with no
arguments, as `(setting)`. Unlike Scheme's parameters, you cannot mutate a param
by calling `(setting new-value)`; passing an argument is an error, and temporary
changes always go through `with-params`.

## Defining and reading a param

Use [`defparam`](/reference/otium.core/#defparam) at top level to define a param
with its default value. Call the param with no arguments to read its current
value.

Suppose a program formats a café menu, where `format-menu` calls `format-item`,
which calls `format-price`. Only the bottom functions need the currency and the
language:

```otium
(defparam currency "$")
(defparam language :en)

(def menu
  [{:names {:en "Soup" :fr "Soupe"} :price 6}
   {:names {:en "Bread" :fr "Pain"} :price 3}])

(def (format-price amount)
  (str (currency) amount))

(def (format-item item)
  (str (get (get item :names) (language)) " - " (format-price (get item :price))))

(def (format-menu items)
  (string-join ", " (map format-item items)))

(currency)
; => "$"

(format-menu menu)
; => "Soup - $6, Bread - $3"
```

`format-menu` does not take `currency` or `language` as arguments, and it does
not know which helper reads them.

## Overriding a param with `with-params`

Use [`with-params`](/reference/otium.core/#with-params) to give one or more
params new values for the dynamic extent of its body. Every function called
while that body is running sees the new values, no matter how many calls down it
is.

```otium
(with-params ((currency "€")
              (language :fr))
  (format-menu menu))
; => "Soupe - €6, Pain - €3"

(format-menu menu)
; => "Soup - $6, Bread - $3"
```

When `with-params` finishes, the previous values return automatically. That
holds even when the body raises an error:

```otium
(try
  (with-params ((currency "£"))
    (error "printer jammed"))
  (catch _
    (currency)))
; => "$"
```

You will also meet built-in params in the standard library. Output functions
such as `println` and `write` send their output to
[`current-output-port`](/reference/otium.core/#current-output-port), which you
can redirect for a block of code with `with-params`. See [Files and I/O](io.md)
for how ports work.

## How params differ from `let`

A [`let`](/reference/otium.core/#let) binding is lexically scoped: only code
written inside the `let` sees the new binding. A function defined outside the
`let` still sees the variable from where it was defined. A `with-params` binding
is dynamically scoped: any function called during the body sees the new value,
regardless of where that function was written.

Compare a plain variable rebound with `let` against a param rebound with
`with-params`:

```otium
;; Lexical binding with let
(def plain-currency "$")
(def (plain-price amount)
  (str plain-currency amount))

(let ((plain-currency "€"))
  (list plain-currency (plain-price 6)))
; => ("€" "$6")
```

```otium
;; Dynamic binding with with-params
(with-params ((currency "€"))
  (list (currency) (format-price 6)))
; => ("€" "€6")
```

Inside the `let`, `plain-currency` evaluates to `"€"`, while `plain-price` still
reads `"$"` from its own lexical scope. Inside `with-params`, both `(currency)`
and `format-price` read `"€"`.

## Closures and delayed calls

Because a param looks up the value active when it is read, a function created
inside `with-params` does not capture that dynamic binding. If you call the
function after `with-params` has returned, it sees whatever value the param has
at call time:

```otium
(def delayed-price
  (with-params ((currency "€"))
    (fn (amount) (format-price amount))))

(delayed-price 6)
; => "$6"
```

When a closure needs the param's value from the time the closure was created,
read it into a `let` binding first, then rebind it when the closure runs:

```otium
(def euro-price
  (with-params ((currency "€"))
    (let ((saved (currency)))
      (fn (amount)
        (with-params ((currency saved))
          (format-price amount))))))

(euro-price 6)
; => "€6"
```

## Params and threads

A new thread inherits a snapshot of the param bindings active when it was
started, so later `with-params` changes in the parent or child thread do not
affect each other. See [Concurrency](concurrency.md) for spawning and
coordinating threads.

## Param, argument, or `def`

Prefer a regular function argument when a function directly needs a value.
Arguments make data flow visible at the call site and avoid surprises with
closures.

Use a plain [`def`](/reference/otium.core/#def) for constants and program-wide
values that do not vary by call context, such as the `menu` data above.

Reach for a param when a setting is contextual and has to pass through
intermediate code that has no use for it, such as formatting options, output
destinations, or timeouts.

<!-- generated from params.md.spec sha256:63aa1fa6c9b5eaaed3f73d8b833c5ed64a00cca3c0dc7b3108b6f9a104f6c99f -->
