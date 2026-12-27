---
title: "Data structures"
prompt: |
  Write a guide to lists, arrays and tables in Otium, for a programmer who knows
  some Lisp and is learning Otium. They should come away knowing when to use a
  list, an array or a table, and how to build, read, change and transform each.
  Point out where Otium differs from Scheme and Clojure: arrays and tables are
  mutable, `put!` changes the collection while `put` returns a changed copy, and
  putting `nil` in a table deletes the key.
---

## Theme

The examples keep the records of a beekeeper: hives, their honey in kilos, and
a list of jobs for the day. Use the same names through the page.

## Cover

Open with which to reach for: an array for items in order that you index or
add to, a table for looking things up by key, a list for code and for work that
goes from the front. Then, in order:

1. Arrays: building one, reading by position, adding and removing at the end.
2. Tables: building one, reading with a default, adding, changing and removing
   keys, and that they keep the order keys were added. Say that a missing key
   reads as `nil`, that putting `nil` removes the key, and that `#f` is the
   value to store for "no". Show reading and changing a value inside a nested
   table.
3. `put!` and `put` side by side on the same table.
4. Lists: `list`, `cons`, `car`, `cdr`, and testing for the empty list.
5. Transforming: `map`, `filter`, `reduce` and `sort`, and that the result is
   the same kind of collection as the input. Say which don't take a table, and
   use `keys`, `values` or `for` there. Link to [Loops](loops.md).
6. Sharing: two names can refer to one collection, so a change through one is
   seen through the other. `copy` copies only the outer level.

Link to [Pattern matching](matching.md) for unpacking, to
[Values and types](values.md) for comparing, and to
[Records and classes](classes.md) for data with fixed fields.
