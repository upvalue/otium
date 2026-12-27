---
title: "Macros"
prompt: |
  Write a guide to writing macros in Otium, for a programmer who knows some Lisp
  and is learning Otium. They should come away able to write a macro that is safe
  to use from any namespace, and know when a function would do instead. Point out
  where Otium's ``#` `` templates differ from Common Lisp's backquote and from
  Scheme's `syntax-rules`.
---

## Theme

The examples build small tools for a workshop log: a macro that runs its body
only when logging is on, and one that notes how a step went. Use the same names
through the page.

## Cover

Open with what a macro is for: a function gets values, so it can't decide
whether an argument runs, or make a new name for its caller. A macro gets the
code itself and returns new code. Say to write a function unless one of those
is needed.

Then, in order:

1. A first macro that decides whether its body runs. Show what it turns into
   with `macroexpand-1`.
2. Templates: ``#` ``, comma to put in a piece of code, comma-at to put in a
   list of them. A name in the template means the one in the macro's own
   namespace, so the macro works from other namespaces and can use private
   helpers.
3. Evaluating an argument once: show the bug where an argument runs twice, and
   the fix with a `name#` binding. Say why `name#` can't clash with a name the
   caller uses.
4. Using the caller's name on purpose with `,'name`, in one example.
5. Plain backquote is for data, not for macro templates.
6. After changing a macro in a running program, load the code that uses it
   again. Link to [Live programming](live-programming.md).

Leave out `symbol-macrolet` and walking code by hand.
