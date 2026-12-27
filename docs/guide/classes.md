# ✨ Records and classes

Otium gives you three ways to represent structured data: tables, records, and
classes. Tables are the default for loose or open-ended data where keys come and
go; see [Data structures](data-structures.md) for how they work. Reach for a
record when a value has a fixed set of fields, a misspelt field name should fail
immediately, and you want a compact layout without dispatch. Reach for a class
when behaviour should vary by the kind of value through generic functions, or
when its fields may need to change while a program is running.

The examples below build pieces of a small text adventure to show how records,
classes, abstract types, and generic functions fit together.

## Records

Declare a record type with [`defrecord`](/reference/otium.core/#defrecord),
giving it a name and a parenthesized list of field names. A `Position` record
holds a room's coordinates:

```otium
(defrecord Position (x y))

(def hall (make-position :x 0 :y 0))

(position? hall)           ; => #t
(position-x hall)          ; => 0
(hall :y)                  ; => 0

(set-position-x! hall 2)   ; => 2
(set! (hall :y) -1)        ; => -1
(list (hall :x) (hall :y)) ; => (2 -1)
```

`defrecord` generates a constructor (`make-position`), a predicate
(`position?`), a reader for each field (`position-x`, `position-y`), and a
writer (`set-position-x!`, `set-position-y!`). Any field omitted from the
constructor defaults to `nil`. You can also read a field by calling the record
with a keyword, as in `(hall :y)`, and write it with `(set! (hall :y) -1)`.
Passing an unknown field keyword to the constructor, reader, or writer raises an
error.

Pass `:immutable #t` when a record's fields should never change after
construction:

```otium
(defrecord Exit (direction destination) :immutable #t)

(def north-door (make-exit :direction :north :destination "Vault"))
(exit-destination north-door) ; => "Vault"
```

An immutable record has no generated writer functions, and `set!` on its fields
raises an error. Immutability is shallow: if a field holds an array or table,
that collection can still be mutated.

Records have no inheritance and do not participate in generic dispatch. A
record's fields and mutability also cannot change in a running process:
evaluating the same `defrecord` again reuses the type, while changing its field
list or `:immutable` setting is an error.

## Classes

Declare a class with [`defclass`](/reference/otium.core/#defclass) and construct
instances with [`make`](/reference/otium.core/#make). Each slot is either a bare
name (required at construction) or a list with an `:init` default expression:

```otium
(defclass Troll
  name
  (awake :init #t))

(def guard (make Troll :name "Bridge Troll"))

(guard :name)           ; => "Bridge Troll"
(guard :awake)          ; => #t
(set! (guard :awake) #f) ; => #f
(guard :awake)          ; => #f
```

Calling `(make Troll)` without `:name` raises an error because `name` has no
`:init` clause. Default expressions run each time an instance is constructed
without that keyword, so a mutable default like `(items :init [])` gives every
instance its own array.

Slots are read by calling the instance with a keyword and written with `set!`.
Reading, writing, or passing an unknown slot keyword raises an error. Like
tables and records, class instances compare by identity under `equal?`.

## Abstract types and `:is`

In Otium, concrete classes are final: a class cannot extend another class. If
you have used CLOS or Java, this is a deliberate difference. Instead of
inheriting slots from a parent class, you group classes under abstract types
declared with [`defabstract`](/reference/otium.core/#defabstract) and connect
them with `:is`.

Abstract types have no slots and cannot be constructed with `make`. They exist
to name a category for dispatch and type tests. Shared behaviour lives in
methods written on the abstract type rather than in inherited fields.

```otium
(defabstract Item)
(defabstract Creature)

(defclass Sword
  :is Item
  name
  (damage :init 5)
  (cursed :init #f))

(defclass Potion
  :is Item
  name
  (potency :init 3)
  (cursed :init #f))

(defclass Troll
  :is Creature
  name
  (awake :init #t))

(defclass Bat
  :is Creature
  name
  (awake :init #t))

(def blade (make Sword :name "Iron Sword"))
(def elixir (make Potion :name "Sleep Potion"))
(def cave-bat (make Bat :name "Cave Bat"))

(is-a? blade Sword)    ; => #t
(is-a? blade Item)     ; => #t
(is-a? guard Creature) ; => #t
```

Notice that `guard`, constructed earlier, is now a `Creature` too: redeclaring
`Troll` with `:is Creature` updated the existing class.

[`is-a?`](/reference/otium.core/#is-a?) tests whether a value belongs to a class
or any of its abstract ancestors. An abstract type can itself declare `:is`
another abstract type, and every type sits below `Object`, which also covers
built-in types such as `Number` and `String`.

## Generic functions and methods

A generic function picks which method to run from the types of its arguments.
Declare the generic with [`defgeneric`](/reference/otium.core/#defgeneric), then
attach methods with [`defmethod`](/reference/otium.core/#defmethod):

```otium
(defgeneric (describe-thing thing))

(defmethod (describe-thing (item Item))
  (str (item :name) " (item)"))

(defmethod (describe-thing (creature Creature))
  (str (creature :name)
       (if (creature :awake) " (awake)" " (asleep)")))

(defmethod (describe-thing (sword Sword))
  (str (sword :name) ", damage " (sword :damage)))

(describe-thing elixir)   ; => "Sleep Potion (item)"
(describe-thing blade)    ; => "Iron Sword, damage 5"
(describe-thing cave-bat) ; => "Cave Bat (awake)"
```

When `(describe-thing blade)` runs, both the `Item` method and the `Sword`
method apply. `Sword` is more specific than `Item`, so Otium runs the `Sword`
method. For `elixir`, only the `Item` method applies. A bare parameter without a
type specializes on `Object` and matches any value.

Generic functions dispatch on all of their arguments, not just the first:

```otium
(defgeneric (use item target))

(defmethod (use (item Item) (target Creature))
  (str "Nothing happens to " (target :name) "."))

(defmethod (use (sword Sword) (troll Troll))
  (str (sword :name) " strikes " (troll :name) " for " (sword :damage) " damage."))

(defmethod (use (potion Potion) (bat Bat))
  (set! (bat :awake) #f)
  (str (bat :name) " falls asleep."))

(use blade guard)     ; => "Iron Sword strikes Bridge Troll for 5 damage."
(use elixir cave-bat) ; => "Cave Bat falls asleep."
(use blade cave-bat)  ; => "Nothing happens to Cave Bat."
```

One method is more specific than another only if every one of its parameter
types is at least as specific as the corresponding parameter of the other, and
at least one is strictly more specific. If you defined both
`(use (sword Sword) (target Creature))` and `(use (item Item) (troll Troll))`,
neither would beat the other for `(use blade guard)`. Otium treats that tie as
an ambiguity error instead of picking left-to-right; defining a method for
`(Sword Troll)` resolves it.

You can add or replace methods at any time in a running program. Defining a
method with the same signature replaces the previous one without restarting.

## Calling the next method and `:around`

A more specific method often wants to build on a less specific one. Add
`:next name` right after the method signature to bind a local procedure that
invokes the remaining applicable methods (or `#f` if none remain). Pass every
argument explicitly when calling it:

```otium
(defmethod (describe-thing (troll Troll))
  :next next
  (str (next troll) ", guarding the bridge"))

(describe-thing guard) ; => "Bridge Troll (asleep), guarding the bridge"
```

When a concern cuts across several methods, attach an `:around` method. Around
methods run outside primary methods: they can inspect arguments, short-circuit
the call, or delegate to the primary method through `:next`. Here, an `:around`
method on `use` makes any cursed item misfire without touching the primary
methods:

```otium
(defmethod :around (use (item Item) (target Creature))
  :next next
  (if (item :cursed)
      (str (item :name) " misfires.")
      (next item target)))

(def hexed-blade (make Sword :name "Cursed Blade" :cursed #t))

(use hexed-blade guard) ; => "Cursed Blade misfires."
(use blade guard)       ; => "Iron Sword strikes Bridge Troll for 5 damage."
```

## Changing a class while the program runs

Unlike records, classes can gain, lose, or reorder slots while a program is
running. Redeclaring `Troll` with a new `health` slot updates the class in
place. Existing instances keep their identity and existing slot values, and pick
up the new slot's `:init` default on their next access:

```otium
(defclass Troll
  :is Creature
  name
  (awake :init #t)
  (health :init 30))

(guard :health) ; => 30
(guard :name)   ; => "Bridge Troll"
```

When a class change renames a slot or adds a required slot with no `:init`
default, Otium cannot fill it automatically. Define a method on
[`update-instance`](/reference/otium.core/#update-instance), which receives the
migrating instance and a table of its previous slot values keyed by slot
keyword:

```otium
(defmethod (update-instance (troll Troll) old-slots)
  (set! (troll :state)
        (if (get old-slots :awake) :awake :asleep)))

(defclass Troll
  :is Creature
  name
  state
  (health :init 30))

(guard :state)  ; => :asleep
(guard :health) ; => 30
```

Migration happens lazily when an existing instance is next touched. If
`update-instance` fails or leaves a new required slot unset, the old slot data
stays intact so you can fix the updater and try again. For more on reloading
definitions in a running program, see [Live programming](live-programming.md).

## Which to reach for

Use a table for ad-hoc maps and data whose keys are not fixed in advance. Use a
record for plain data with a fixed shape where a typo should be caught
immediately, and use a class when values need generic dispatch or slots that can
evolve while the program runs.

<!-- generated from classes.md.spec sha256:716d460b2ebe1aaddcb5e1048b4852a3500aee8a7c11e6670a545331518cda35 -->
