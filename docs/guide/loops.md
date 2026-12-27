# ✨ Loops

Reach for [`for`](/reference/otium.core/#for) first when you need a loop in
Otium. It walks collections, counts ranges, tracks changing state and builds
results in one form. Both `for` and [`dotimes`](/reference/otium.core/#dotimes)
are part of `otium.core`, so you can use them anywhere without a `require`.

Unlike nested loops or Clojure's `for`, the clauses of a single `for` step
together in lockstep. Each pass advances every clause once, and the loop ends as
soon as any driver runs out.

## The shape of `for`

A `for` loop has an optional name, a list of clauses, an optional `=> final`
result expression and zero or more body expressions:

```otium
(for [name] (clause ...) [=> final] body ...)
```

Each pass binds the driver variables, runs the body, and steps every clause.
When a driver runs out, `for` evaluates `final` and returns its value. Without
`=>`, `for` returns `nil`.

Suppose a dragon keeps its hoard as a list of coin values and wants to count the
gold:

```otium
(def hoard '(5 12 3 40 7))

(for ((coin :in hoard)
      (gold :sum coin))
  => gold)
; => 67
```

Here `(coin :in hoard)` drives the loop and `(gold :sum coin)` adds each coin to
`gold`. No body is needed when the clauses do all the work.

## Drivers

Drivers supply values to each pass and decide when the loop stops.

### Sequences: `(x :in seq)`

`:in` walks lists, arrays and strings. Over a string, it binds each character in
turn. Checking the runes carved above the cave:

```otium
(for ((ch :in "GOLD")
      (runes :collect ch))
  => runes)
; => (#\G #\O #\L #\D)
```

### Tables: `(k v :in table)`

With two names before `:in`, `for` walks a table in insertion order, binding
each key and value. Taking stock of the dragon's gems:

```otium
(def gems {:ruby 3 :emerald 5 :opal 1})

(for ((gem count :in gems)
      (tally :collect [gem count]))
  => tally)
; => ([:ruby 3] [:emerald 5] [:opal 1])
```

### Ranges: `(i :range [start] end [step])`

`:range` counts from `start` (default `0`) up to `end`, stepping by `step`
(default `1`). The end is exclusive, so counting from 1 to 10 is
`(day :range 1 11)`.

Counting days spent sleeping on the hoard, and counting down with a negative
step:

```otium
(for ((day :range 1 6)
      (days :collect day))
  => days)
; => (1 2 3 4 5)

(for ((day :range 5 0 -1)
      (countdown :collect day))
  => countdown)
; => (5 4 3 2 1)
```

### Stepped variables: `(x := init next)`

`:=` binds a variable to `init` on the first pass and updates it to `next` after
each pass. It does not stop the loop on its own, so pair it with a driver.
Tracking a dragon's gold as each day's raid adds 25 coins:

```otium
(for ((day :range 1 5)
      (gold := 100 (+ gold 25))
      (log :collect [day gold]))
  => log)
; => ([1 100] [2 125] [3 150] [4 175])
```

## Clauses step together

Multiple drivers in one `for` advance side by side. The loop stops as soon as
the shortest driver finishes. Matching days to the villages the dragon raids:

```otium
(def villages ["Oakhaven" "Millford" "Redwall"])

(for ((day :range 1 10)
      (village :in villages)
      (raids :collect [day village]))
  => raids)
; => ([1 "Oakhaven"] [2 "Millford"] [3 "Redwall"])
```

The range could count to 9, but `villages` has three entries, so the loop stops
after three passes.

To visit every pair from two collections, nest one `for` inside another. An
inner `for` cannot add directly to an outer loop's accumulator, so there are two
ways to build a single flat result.

The first way collects a list from each inner loop and joins them with
[`append`](/reference/otium.core/#append) in `=>`:

```otium
(def chambers [:north :south])
(def shifts [:dawn :dusk])

(for ((chamber :in chambers)
      (rows :collect (for ((shift :in shifts)
                           (pairs :collect [chamber shift]))
                       => pairs)))
  => (apply append rows))
; => ([:north :dawn] [:north :dusk] [:south :dawn] [:south :dusk])
```

The second way allocates one array outside the loops and calls
[`push!`](/reference/otium.core/#push!) from the inner body:

```otium
(let ((patrols []))
  (for ((chamber :in chambers))
    (for ((shift :in shifts))
      (push! patrols [chamber shift])))
  patrols)
; => [[:north :dawn] [:north :dusk] [:south :dawn] [:south :dusk]]
```

## Accumulators and `=>`

`for` has three accumulators:

- `(name :collect expr [:when test])` builds a list.
- `(name :collect-array expr [:when test])` builds an array.
- `(name :sum expr [:when test])` adds numbers, starting from `0`.

Each accumulator takes an optional `:when test` guard that skips the update when
`test` is `nil` or `#f`. Read accumulator names in the `=>` expression. You can
gather several results in one pass and return them together in an array:

```otium
(def treasures
  [{:name "Sun Crown" :kind :gold :weight 12}
   {:name "Star Ruby" :kind :gem :weight 2}
   {:name "Iron Shield" :kind :armor :weight 18}
   {:name "Moon Goblet" :kind :gold :weight 5}])

(for ((item :in treasures)
      (gold-names :collect (item :name) :when (eq? (item :kind) :gold))
      (heavy :collect-array (item :name) :when (>= (item :weight) 10))
      (total-weight :sum (item :weight)))
  => [gold-names heavy total-weight])
; => [("Sun Crown" "Moon Goblet") ["Sun Crown" "Iron Shield"] 37]
```

Any other fold is a `:=` variable read in `=>`. Finding the largest coin in the
hoard:

```otium
(for ((coin :in hoard)
      (biggest := 0 (if (> coin biggest) coin biggest)))
  => biggest)
; => 40
```

## Named loops

When a loop needs to skip work or stop early, give it a name right after `for`:

```otium
(for next (clause ...) => final body ...)
```

A named loop goes round only when the body calls `(next)` in tail position.
Returning a value without calling `(next)` stops the loop immediately and
returns that value instead of running `=>`. Calling `(next :done)` steps the
clauses for the current pass and then returns `final`.

To skip the rest of a pass, call `(next)` in the skip branch and at the end of
the other branch. Keeping every treasure except armor:

```otium
(let ((kept []))
  (for next ((item :in treasures))
    => kept
    (cond
      ((eq? (item :kind) :armor) (next))
      (else
       (push! kept (item :name))
       (next)))))
; => ["Sun Crown" "Star Ruby" "Moon Goblet"]
```

To stop early and return a value without running `=>`, return that value instead
of calling `(next)`. Finding the first coin in the hoard worth more than 20:

```otium
(for next ((coin :in hoard))
  => nil
  (if (> coin 20)
      coin
      (next)))
; => 40
```

To include the current pass in the accumulators and exit through `=>`, call
`(next :done)`. Taking coins from the hoard until the pile reaches at least 20
gold:

```otium
(for next ((coin :in hoard)
           (gold :sum coin)
           (taken :collect coin))
  => [gold taken]
  (if (>= (+ gold coin) 20)
      (next :done)
      (next)))
; => [20 (5 12 3)]
```

Calls to the loop name must sit in tail position; calling `(next)` inside
another expression runs the rest of the loop as a nested call instead of
stepping, and lint warns with [`L0203`](/reference/diagnostics/#L0203).

## Cost

`for` costs about the same as the named `let` you would write by hand, so there
is no reason to avoid it in fast code.

## `dotimes`

`(dotimes (i count) body ...)` evaluates `count` once, runs the body with `i`
from `0` up to `count` (exclusive), and returns `nil`. Logging four days of
sleep on the hoard:

```otium
(let ((naps []))
  (dotimes (day 4)
    (push! naps day))
  naps)
; => [0 1 2 3]
```

## Named `let`

Otium supports Scheme's named [`let`](/reference/otium.core/#let):
`(let loop ((x init) ...) ... (loop next ...))`. Use it when the control flow
does not fit `for`'s lockstep clauses, such as walking a nested structure.
Counting coins stored inside nested chests:

```otium
(def chests '(5 (12 (3 40)) 7))

(let count ((pile chests) (gold 0))
  (cond
    ((null? pile) gold)
    ((pair? (car pile))
     (count (append (car pile) (cdr pile)) gold))
    (else
     (count (cdr pile) (+ gold (car pile))))))
; => 67
```

## Other ways to loop

For loops driven by mutable state, use [`while`](/reference/otium.core/#while);
see [Control flow](control-flow.md). When a loop only transforms or folds one
collection, [`map`](/reference/otium.core/#map),
[`filter`](/reference/otium.core/#filter) and
[`reduce`](/reference/otium.core/#reduce) are often shorter; see [Data
structures](data-structures.md).

<!-- generated from loops.md.spec sha256:28fd2e7be4f90d1dd9c21b16ea88c9590ec12e0a2046adde9b599dc2b0e2d599 -->
