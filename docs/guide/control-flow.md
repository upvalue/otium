# ✨ Control flow

Every branching and sequencing form in Otium is an expression that returns a
value. You can pass an `if` or `cond` as an argument, bind its result in `let`,
or return it from a function without a separate assignment step.

Only `nil` and `#f` are false. Every other value is true, including `0`, `""`,
and the empty list `'()`. If you are coming from Common Lisp or Emacs Lisp,
watch out for `'()`: it is truthy in Otium. See [Values and types](values.md)
for the full rules on truthiness and equality.

The examples below run a lighthouse using three readings: `darkness` (from `0`
at noon to `10` at pitch black), `fog?` (`#t` or `#f`), and `ships-near` (the
count of ships in range).

## `if`

[`if`](/reference/otium.core/#if) evaluates a test and then runs only the chosen
branch.

```otium
(def darkness 8)
(def fog? #t)
(def ships-near 2)

(if (>= darkness 7) :lamp-on :lamp-off)
;; => :lamp-on
```

Because `if` returns a value, it fits inside another expression:

```otium
(str "Beacon: " (if (>= darkness 7) "lit" "standby"))
;; => "Beacon: lit"
```

The else branch is optional. When you leave it out and the test is false, `if`
returns `nil` (unlike Scheme, where the result of a one-armed `if` is
unspecified):

```otium
(if (> ships-near 5) :extra-watch)
;; => nil
```

## `when` and `unless`

Each branch of `if` takes a single expression. When you have only one branch and
want several steps, use `when` to run them on a truthy test, or `unless` to run
them on a falsy test.

Both evaluate their body expressions in order and return the last one. If the
branch does not run, they return `nil`.

```otium
(def log [])

(when fog?
  (push! log :sound-horn)
  (push! log :check-pressure)
  :horn-sounded)
;; => :horn-sounded

(unless (= ships-near 0)
  (push! log :record-bearings)
  ships-near)
;; => 2

log
;; => [:sound-horn :check-pressure :record-bearings]

(when (< darkness 4)
  (push! log :trim-wick)
  :trimmed)
;; => nil
```

## `cond` and `case`

Use [`cond`](/reference/otium.core/#cond) for a chain of tests. It checks
clauses from top to bottom and runs the body of the first clause whose test is
truthy. Each clause can have multiple expressions, and the last expression is
the result. An `else` clause at the end serves as the fallback; without one,
`cond` returns `nil` if no test matches.

```otium
(def (keeper-action darkness fog? ships-near)
  (cond
    ((> ships-near 0) :active-watch)
    (fog? :fog-horn)
    ((>= darkness 7) :steady-beam)
    ((>= darkness 4) :dusk-check)
    (else :standby)))

(keeper-action 8 #t 2) ;; => :active-watch
(keeper-action 5 #f 0) ;; => :dusk-check
(keeper-action 1 #f 0) ;; => :standby
```

When you are comparing one value against known constants, use
[`case`](/reference/otium.core/#case). It evaluates the target expression once
and compares it against each clause's list of literals using
[`equal?`](/reference/otium.core/#equal?). Literals in a `case` clause are not
evaluated, so symbols are written without a quote. Like `cond`, `else` is the
fallback and an unmatched value without `else` returns `nil`.

```otium
(def (horn-interval weather)
  (case weather
    ((:fog :mist) 30)
    ((:squall :storm) 15)
    ((:clear) nil)
    (else 60)))

(horn-interval :mist)  ;; => 30
(horn-interval :clear) ;; => nil
```

## `and` and `or`

[`and`](/reference/otium.core/#and) and [`or`](/reference/otium.core/#or)
evaluate their arguments left to right and stop as soon as the outcome is
decided, returning the deciding value.

`and` returns the first falsy value (`nil` or `#f`), or the last value if all of
them are truthy. `(and)` with no arguments returns `#t`.

`or` returns the first truthy value, or the last value if all of them are falsy.
`(or)` with no arguments returns `#f`.

```otium
(and fog? (> ships-near 0) :double-blast)
;; => :double-blast

(and (> darkness 9) (error "should not run"))
;; => #f
```

Because `or` returns the first truthy value, it is a handy fallback when a
lookup might return `nil`:

```otium
(def station {:lamp-on? #f})

(or (station :horn-interval) 60)
;; => 60
```

Watch out when `#f` is a legitimate value. Because `or` treats both `nil` and
`#f` as false, it replaces an explicit `#f` with the fallback too. When you only
want to replace a missing value, test with [`nil?`](/reference/otium.core/#nil?)
instead:

```otium
(or (station :lamp-on?) #t)
;; => #t

(let ((setting (station :lamp-on?)))
  (if (nil? setting) #t setting))
;; => #f
```

## `begin`

[`begin`](/reference/otium.core/#begin) evaluates expressions in order and
returns the last one, or `nil` if given none. Reach for it when the syntax only
accepts a single expression, most often one branch of an `if`:

```otium
(if (> ships-near 0)
    (begin
      (push! log :log-traffic)
      :watch-posted)
    :all-clear)
;; => :watch-posted
```

Forms that already take a body do not need `begin`. Function bodies (`def` and
`fn`), `let`, `when`, `unless`, `cond` clauses, `case` clauses, and `while` all
evaluate multiple expressions in sequence on their own.

## `while`

[`while`](/reference/otium.core/#while) repeats its body as long as its test is
truthy, and returns `nil` when the loop ends.

```otium
(def ships-left ships-near)
(def sighted [])

(while (> ships-left 0)
  (push! sighted ships-left)
  (set! ships-left (- ships-left 1)))
;; => nil

sighted
;; => [2 1]
```

For iterating over collections, building lists or arrays, and tail-recursive
loops, see [Loops](loops.md).

## Which to reach for

Use `if` for two branches that each produce a value, or a single short
expression where `nil` is the result you want when the test is false.

Use `when` or `unless` for a single branch with side effects or more than one
step.

Use `cond` for three or more conditions, and `case` when every branch compares
the same value against literal constants.

Use `and` and `or` for short-circuiting combinations, or `or` for a default when
`#f` is never a valid value.

Use `begin` only inside a single-expression slot such as an `if` branch.

When the choice depends on the shape of a value, such as unpacking a table,
list, or array, reach for [`match`](/reference/otium.core/#match) instead; see
[Pattern matching](matching.md).

<!-- generated from control-flow.md.spec sha256:53a6e7f16402f0ad8430befb6150fcbc5b450dd08b9d442e3daa55132ab51136 -->
