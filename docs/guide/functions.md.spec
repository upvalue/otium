---
title: "Functions"
prompt: |
  Write a guide to writing and calling functions in Otium, for a programmer who
  knows some Lisp and is learning Otium. They should come away able to write
  functions with optional and rest arguments, know that tail calls don't grow the
  stack, and know that tables, arrays and keywords can be called like functions.
  Point out where Otium differs from Scheme: `def` defines functions, `&optional`
  takes defaults, and optional and rest parameters can't be combined.
---

## Theme

The examples plan a dinner: scaling a recipe, adding up what it costs and
picking dishes. Use the same names through the page.

## Cover

In order:

1. Defining a function with `def`, and an unnamed one with `fn`. The last
   expression is the result.
2. Optional arguments and their defaults. A default can use an earlier
   argument. Passing `nil` counts as passing something, so the default is not
   used; say this plainly.
3. Any number of arguments, and `apply` to call a function with arguments that
   are already in a list. Say that a function which takes one list is usually
   the better choice.
4. Functions that remember the values around them, with one example that
   returns a function.
5. Recursion and tail calls: a call in the last position doesn't use more
   stack. Point to [Loops](loops.md) for the usual way to repeat something.
6. Tables, arrays and keywords as functions, and where that reads well, such
   as passing a keyword to `map`.
7. Three helpers from `otium.extra`: `->` for reading nested calls in order,
   `partial` and `comp`. One example each.
