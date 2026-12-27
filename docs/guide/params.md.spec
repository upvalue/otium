---
title: "Dynamic params"
prompt: |
  Write a guide to dynamically scoped settings in Otium, for a programmer who
  knows some Lisp and is learning Otium. They should come away knowing when a
  setting belongs in a param rather than an argument or a global, and how to set
  one for a stretch of code. Point out that params work like Scheme's
  `parameterize`, with `(setting)` to read one.
---

## Theme

The examples print a menu, where the currency and the language are settings
that functions several calls down need. Use the same names through the page.

## Cover

Open with the problem: a function deep in a program needs a setting, and every
function on the way would have to pass it along. A global would work until one
part of the program needs a different value for a while.

Then, in order:

1. `defparam` and reading the value.
2. `with-params`, showing that functions called from its body see the new
   value, and that the old value is back afterwards, even after an error.
3. How this differs from `let`: a `let` is only seen by the code written
   inside it. One short example of each, side by side.
4. The trap: a function that is made inside `with-params` and called after it
   has ended sees the value at the time of the call. Show saving the value in a
   `let` first.
5. What a new thread sees for a param set by the code that started it. Find
   out and say so in a sentence, with a link to
   [Concurrency](concurrency.md).
6. When to use a param, an argument or a plain `def`. Prefer an argument
   unless the setting has to pass through code that has no use for it.

Mention `current-output-port` as a param the reader will meet, with a link to
[Files and I/O](io.md).
