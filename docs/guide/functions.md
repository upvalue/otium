# ✨ Functions

Functions in Otium are ordinary values: you can bind them to names, pass them as
arguments, and return them from other functions. If you know Scheme, calls,
lexical closures, and proper tail calls work the same way. The main differences
are the form names (`def` and `fn` instead of `define` and `lambda`), built-in
`&optional` parameter defaults, and callable tables, arrays, and keywords.

## Defining functions

Define a named function with [`def`](/reference/otium.core/#def) by putting the
name and its parameters in a list, followed by the body expressions. An optional
docstring can sit right after the parameter list. The last expression in the
body is the return value.

```otium
(def (scale amount guests)
  "Scale a per-person amount for the given number of guests."
  (* amount guests))

(scale 150 6) ; => 900
```

Create an unnamed function with [`fn`](/reference/otium.core/#fn). This is handy
when passing a short function directly to a higher-order function like
[`map`](/reference/otium.core/#map):

```otium
(map (fn (amount) (scale amount 6)) [150 50 30])
; => [900 300 180]
```

## Optional arguments

Unlike Scheme, Otium supports optional positional parameters directly in `def`
and `fn`. Place `&optional` in the parameter list, followed by `(name default)`
pairs.

A default expression runs only when the caller omits that argument. Defaults are
evaluated left to right, so a later default can use any earlier parameter:

```otium
(def (dinner-budget per-guest &optional (guests 4) (tip (/ (* per-guest guests) 10)))
  (+ (* per-guest guests) tip))

(dinner-budget 20)      ; => 88
(dinner-budget 20 6)    ; => 132
(dinner-budget 20 6 0)  ; => 120
```

Passing `nil` counts as passing an argument, so the default is not used. Only
omitting the argument triggers its default:

```otium
(def (label-dish name &optional (note "tonight"))
  (if note
      (str name " (" note ")")
      name))

(label-dish "Roast chicken")          ; => "Roast chicken (tonight)"
(label-dish "Apple tart" "dessert")   ; => "Apple tart (dessert)"
(label-dish "Green salad" nil)        ; => "Green salad"
```

Optional and rest parameters cannot be combined in the same function.

## Variable arguments and apply

To accept any number of trailing arguments, put `&` or `.` before the final
parameter name, as in `(def (total-cost & costs) ...)` or
`(def (total-cost . costs) ...)`. Inside the function, the extra arguments
arrive as a proper list. (In `fn`, a single bare symbol like `(fn costs ...)`
collects all arguments into a list.)

```otium
(def (total-cost & costs)
  (reduce + 0 costs))

(total-cost 18 7 12) ; => 37
```

When the arguments are already in a list or array, call the function with
[`apply`](/reference/otium.core/#apply). Any leading arguments are passed first,
and the elements of the final sequence fill in the rest:

```otium
(def course-costs '(18 7 12))

(apply total-cost course-costs)    ; => 37
(apply total-cost 5 course-costs)  ; => 42
```

In most code, a function that takes a single list or array is a better choice
than rest parameters. Callers often already have a collection, so they can pass
it directly without `apply`, and the call avoids allocating a new list for the
arguments every time.

## Closures

A function remembers the lexical bindings that were in scope where it was
created, even after the enclosing function has returned. You can use this to
build specialized functions on the fly:

```otium
(def (make-scaler guests)
  (fn (amount)
    (* amount guests)))

(def for-six (make-scaler 6))

(for-six 150)              ; => 900
(map for-six [150 50 30])  ; => [900 300 180]
```

Each call to `make-scaler` creates a new function with its own `guests` value.

## Recursion and tail calls

A function can call itself. When a call is in tail position, meaning it is the
last thing the function does before returning with no remaining work around it,
Otium reuses the current stack frame instead of growing the stack.

```otium
(def (sum-costs costs &optional (acc 0))
  (if (null? costs)
      acc
      (sum-costs (cdr costs) (+ acc (car costs)))))

(sum-costs '(18 7 12)) ; => 37
```

Because the recursive call to `sum-costs` is the final expression of its branch,
it runs in constant stack space regardless of how long `costs` is. For everyday
repetition, Otium provides `for` and named `let`; see [Loops](loops.md).

## Tables, arrays, and keywords as functions

Tables, arrays, and keywords can be called directly in function position.
Calling a table looks up a key, calling an array looks up an index, and calling
a keyword looks that keyword up in a table. All three return `nil` when the
entry is missing, or a default value if you pass a second argument.

```otium
(def prices {:chicken 14 :greens 4 :apples 5})

(prices :chicken)    ; => 14
(prices :saffron 0)  ; => 0

(def dishes
  [{:name "Roast chicken" :cost 18 :course :main}
   {:name "Green salad"   :cost 7  :course :side}
   {:name "Apple tart"    :cost 12 :course :dessert}])

(dishes 0)          ; => {:name "Roast chicken" :cost 18 :course :main}
(:name (dishes 0))  ; => "Roast chicken"
```

This reads especially well with higher-order functions like `map` and
[`reduce`](/reference/otium.core/#reduce), where a keyword or table takes the
place of a small anonymous function:

```otium
(map :name dishes)                        ; => ["Roast chicken" "Green salad" "Apple tart"]
(reduce + 0 (map :cost dishes))           ; => 37
(map prices [:chicken :greens :apples])   ; => [14 4 5]
```

## Helpers from otium.extra

The [otium.extra](/reference/otium.extra/) namespace provides three small
helpers for structuring calls and combining functions:

```otium
(require otium.extra :as extra)
```

[`->`](/reference/otium.extra/#->) threads a value through a sequence of calls
as the first argument of each form, so nested calls read in order from top to
bottom. A bare callable name is called with the value alone:

```otium
(extra/-> (dishes 0)
          :name
          (label-dish "serves 6"))
; => "Roast chicken (serves 6)"
```

[`partial`](/reference/otium.extra/#partial) fixes the leading arguments of a
function and returns a new function that accepts the rest:

```otium
(def chicken-for (extra/partial scale 150))

(chicken-for 4) ; => 600
(chicken-for 6) ; => 900
```

[`comp`](/reference/otium.extra/#comp) composes functions from right to left,
passing the result of each into the next:

```otium
(def dish-label (extra/comp label-dish :name))

(map dish-label dishes)
; => ["Roast chicken (tonight)" "Green salad (tonight)" "Apple tart (tonight)"]
```

<!-- generated from functions.md.spec sha256:c22424275cbc12c4e719fb212d80493b6ef6cd49bee923719d90a6b0406b07cf -->
