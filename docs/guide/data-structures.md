# ✨ Data structures

Otium has three everyday collections: arrays, tables and lists.

Reach for an array when you have items in order that you want to index by
position or add to at the end. Reach for a table when you look values up by key.
Reach for a list when you are writing code as data or working through items from
the front.

If you come from Clojure, the main surprise is that arrays and tables in Otium
are mutable. Operations ending in `!`, such as
[`put!`](/reference/otium.core/#put!) and
[`push!`](/reference/otium.core/#push!), change a collection in place.
Non-mutating counterparts like [`put`](/reference/otium.core/#put) return a
changed shallow copy instead. Lists are built from pairs, as in Scheme.

If your data has a fixed set of named fields rather than arbitrary keys, see
[Records and classes](classes.md).

## Arrays

An array holds an ordered sequence of values, indexed from zero. Square brackets
construct one and evaluate each element inside them. Unlike Clojure or some
Scheme dialects, square brackets in Otium are always array syntax, never
interchangeable with parentheses.

Suppose you are keeping records for a small apiary. Start with an array of hive
names:

```otium
(def hives ["North" "Orchard" "Meadow"])

(get hives 0)        ;; => "North"
(hives 1)            ;; => "Orchard"
(get hives 9)        ;; => nil
(length hives)       ;; => 3
```

[`get`](/reference/otium.core/#get) reads by zero-based index and returns `nil`
when the index is out of range. Arrays are also callable, so `(hives 1)` is
shorthand for `(get hives 1)`. [`length`](/reference/otium.core/#length) counts
the elements.

Use `put!` to replace an existing slot, `push!` to append to the end, and
[`pop!`](/reference/otium.core/#pop!) to remove and return the last element:

```otium
(put! hives 1 "South")   ;; => ["North" "South" "Meadow"]
(push! hives "Clover")   ;; => ["North" "South" "Meadow" "Clover"]
(pop! hives)             ;; => "Clover"
hives                    ;; => ["North" "South" "Meadow"]
```

`put!` on an array requires an index that already exists; use `push!` to grow
the array. Calling `pop!` on an empty array returns `nil`.

## Tables

A table maps keys to values and remembers the order in which keys were added.
Curly braces construct one from alternating key and value expressions. Keywords
like `:north` are the usual keys, though other values work too.

Track each hive's honey harvest in kilos:

```otium
(def honey {:north 12 :orchard 8 :meadow 15})

(get honey :north)       ;; => 12
(honey :orchard)         ;; => 8
(:meadow honey)          ;; => 15
(get honey :clover)      ;; => nil
(get honey :clover 0)    ;; => 0
```

Tables and keywords are both callable, so `(honey :orchard)` and
`(:meadow honey)` both look up a key. A missing key reads as `nil`. Pass a third
argument to `get` to supply a default when a key is absent.

Use `put!` to add a new key, change an existing one, or remove one. Putting
`nil` under a key deletes that key from the table:

```otium
(put! honey :clover 6)    ;; => {:north 12 :orchard 8 :meadow 15 :clover 6}
(put! honey :orchard 11)  ;; => {:north 12 :orchard 11 :meadow 15 :clover 6}
(keys honey)              ;; => [:north :orchard :meadow :clover]

(put! honey :meadow nil)  ;; => {:north 12 :orchard 11 :clover 6}
(keys honey)              ;; => [:north :orchard :clover]
```

[`keys`](/reference/otium.core/#keys) returns an array of keys in insertion
order. Updating `:orchard` keeps its place; deleting `:meadow` drops it from the
order.

Because `nil` means "remove this key", a table cannot store `nil` as a value.
When you need to record "no" or "false" in a table, store `#f`.

Tables often hold other tables. [`get-in`](/reference/otium.core/#get-in) walks
a path of keys to read a nested value, and `put!` on the inner table changes it
in place:

```otium
(def yard {:north {:kilos 12 :active #t}
           :orchard {:kilos 11 :active #f}})

(get-in yard [:orchard :active])  ;; => #f
(get-in yard [:north :kilos])     ;; => 12

(put! (yard :orchard) :kilos 14)  ;; => {:kilos 14 :active #f}
(get-in yard [:orchard :kilos])   ;; => 14
```

## Changing in place with `put!` vs copying with `put`

In Scheme, table updates usually mutate in place; in Clojure, updates return a
new persistent map. Otium gives you both, with the `!` suffix marking mutation.

Here are `put` and `put!` side by side on `honey`:

```otium
(def forecast (put honey :meadow 15))
forecast  ;; => {:north 12 :orchard 11 :clover 6 :meadow 15}
honey     ;; => {:north 12 :orchard 11 :clover 6}

(put! honey :meadow 15)  ;; => {:north 12 :orchard 11 :clover 6 :meadow 15}
honey                    ;; => {:north 12 :orchard 11 :clover 6 :meadow 15}
```

`put` copies the table and puts `:meadow` in the copy, leaving `honey` alone.
`put!` changes `honey` directly and returns it. Both also work on arrays.

## Lists

A list is a chain of pairs ending in the empty list `'()`. Lists are cheap to
extend and take apart from the front, and they are how Otium represents code.

Keep the day's jobs for the apiary in a list:

```otium
(def jobs (list "smoke hives" "check brood" "extract honey"))

(car jobs)  ;; => "smoke hives"
(cdr jobs)  ;; => ("check brood" "extract honey")

(def urgent (cons "repair lid" jobs))
urgent      ;; => ("repair lid" "smoke hives" "check brood" "extract honey")
```

[`list`](/reference/otium.core/#list) evaluates its arguments and builds a list.
[`car`](/reference/otium.core/#car) returns the first element,
[`cdr`](/reference/otium.core/#cdr) returns the rest, and
[`cons`](/reference/otium.core/#cons) puts a new element on the front without
changing `jobs`.

In Otium, `'()` is distinct from `nil`, and `'()` is truthy. Test for an empty
list with [`null?`](/reference/otium.core/#null?) rather than `not` or
[`nil?`](/reference/otium.core/#nil?):

```otium
(null? jobs)  ;; => #f
(null? '())   ;; => #t
(null? nil)   ;; => #f
```

## Transforming collections

[`map`](/reference/otium.core/#map), [`filter`](/reference/otium.core/#filter),
[`reduce`](/reference/otium.core/#reduce) and
[`sort`](/reference/otium.core/#sort) work on both arrays and lists. `map`,
`filter` and `sort` return the same kind of collection they were given: an array
produces an array, and a list produces a list.

Extract the honey weights as an array with
[`values`](/reference/otium.core/#values) and transform them:

```otium
(def kilos (values honey))  ;; => [12 11 6 15]

(map (fn (kg) (* kg 1000)) kilos)    ;; => [12000 11000 6000 15000]
(filter (fn (kg) (>= kg 12)) kilos)  ;; => [12 15]
(reduce + 0 kilos)                   ;; => 44
(sort kilos)                         ;; => [6 11 12 15]
```

The same functions on the `jobs` list return lists:

```otium
(map string-upcase jobs)
;; => ("SMOKE HIVES" "CHECK BROOD" "EXTRACT HONEY")

(filter (fn (job) (string-contains? job "hive")) jobs)
;; => ("smoke hives")

(sort jobs)
;; => ("check brood" "extract honey" "smoke hives")
```

None of `map`, `filter`, `reduce` or `sort` accept a table directly. To
transform or summarize a table, extract its `keys` or `values` (both return
arrays), or walk its key/value pairs with [`for`](/reference/otium.core/#for):

```otium
(reduce + 0 (values honey))  ;; => 44

(for ((hive kg :in honey)
      (full :collect-array hive :when (>= kg 12)))
  => full)
;; => [:north :meadow]
```

See [Loops](loops.md) for more on `for`, and the
[otium.core](/reference/otium.core/) reference for helpers like `take`, `drop`,
`concat`, `merge` and `sort-by`.

## Sharing and copying

Binding a mutable collection to another name does not copy it. Both names refer
to the same array or table, so a mutation through one is visible through the
other:

```otium
(def ledger honey)
(put! ledger :north 20)
(honey :north)  ;; => 20
```

[`copy`](/reference/otium.core/#copy) makes a shallow copy of an array or table.
It copies only the outer level, so nested collections are still shared between
the original and the copy:

```otium
(def snapshot (copy yard))

(put! snapshot :clover {:kilos 6 :active #t})
(get yard :clover)               ;; => nil

(put! (snapshot :north) :kilos 20)
(get-in yard [:north :kilos])    ;; => 20
```

Adding `:clover` to `snapshot` leaves `yard` unchanged because the outer table
is a separate copy. Changing `:kilos` inside `(snapshot :north)` also changes
`yard` because both tables hold the same inner `:north` table.

## Going further

- Unpack lists, arrays and tables by shape in [Pattern matching](matching.md).
- See how lists, arrays and tables compare with `equal?` and `eq?` in [Values
  and types](values.md).
- Use [Records and classes](classes.md) when a value has a fixed set of fields
  rather than arbitrary keys.
- Browse every collection operation in [otium.core](/reference/otium.core/).

<!-- generated from data-structures.md.spec sha256:444de0a680b0635c188cb846d995c459254cf2a86212087cdb354ac020f82944 -->
