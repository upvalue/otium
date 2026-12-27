---
title: "Syntax"
prompt: |
  Write a guide to how Otium source is read, for a programmer who knows some Lisp
  and is learning Otium. They should come away able to read any Otium code they
  meet, and know where its syntax differs from Scheme: square brackets make
  arrays, braces make tables, and `nil` is its own value.
---

## Cover

Open with one short program that uses most of the syntax on the page: a
comment, a `def`, a table, an array, a keyword and a string. Take it apart in
the sections that follow, so the reader always has something whole to look
back at.

Then, in order:

1. Calls and lists: the first item says what to do. Comments.
2. The values you can write directly: numbers, strings and their common
   escapes, characters, `#t`, `#f` and `nil`. Symbols and keywords, in a
   sentence or two each, with a link to
   [Strings, symbols and keywords](strings.md).
3. `[...]` and `{...}`. They build a new array or table each time they run, and
   what is inside them is evaluated, unlike a quoted list. Show the two side by
   side. Say that square brackets are not another way to write parentheses, as
   they are in some Schemes, so `let` bindings take parentheses.
4. Quoting: `'`, and backquote with comma and comma-at for data. Say that
   ``#` `` is the template form for macros, and link to [Macros](macros.md).

Leave out a full list of number formats and escapes.
