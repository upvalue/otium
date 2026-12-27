---
title: "Values and types"
prompt: |
  Write a guide to Otium's values and how they compare, for a programmer who
  knows some Lisp and is learning Otium. They should come away knowing which
  values Otium has, which count as false, and which equality test to use. Point
  out where Otium differs from Scheme: `nil` and `'()` are different values,
  there are no rationals or bignums, and `/` returns a float for a fractional
  result.
---

## Cover

In order:

1. The kinds of value, in one small table with an example of each and the
   predicate that recognizes it. Keep to the ones a program uses every day.
   Say which can be changed in place.
2. What counts as false: only `nil` and `#f`. Show that zero, the empty string
   and the empty list are all true, and which test to use for a missing value
   and for an empty list.
3. Numbers: integers and floats, what `/` returns, and converting between the
   two. Say plainly that integers have a limited range and that arithmetic
   wraps past it without an error.
4. Equality: `=` for numbers, `equal?` for contents, `eq?` for the same
   object. Say plainly that tables, records and class instances are `equal?`
   only to themselves, because a reader will expect otherwise, and show what to
   compare instead.

Link to [Data structures](data-structures.md),
[Strings, symbols and keywords](strings.md) and
[Records and classes](classes.md) for the values that have their own page.
