---
title: "Bindings"
prompt: |
  Write a guide to naming values in Otium, for a programmer who knows some Lisp
  and is learning Otium. They should come away knowing how to name things at the
  top level and locally, how to change a binding, and which definitions survive a
  reload. Point out that plain `let` is sequential like Scheme's `let*`, and that
  `def` replaces `define`.
---

## Theme

The examples keep the accounts of a small ferry: the fare, the number of seats
and the passengers carried so far. Use the same names through the page.

## Cover

In order:

1. `def` for values, and in a sentence for functions, with a link to
   [Functions](functions.md). Docstrings, and reading one with `describe`.
2. `let` for local names. Show a later binding that uses an earlier one. Say
   that a local name hides an outer one only inside the `let`. Mention that a
   `let` with a name is a loop, with a link to [Loops](loops.md).
3. `set!` to change a binding. Separate changing which value a name refers to
   from changing what is inside a table or array, since readers mix these up.
   Link to [Data structures](data-structures.md) for the second.
4. `defonce` for state that should survive when a file is loaded again. Say
   why that matters in a language where programs are changed while they run,
   and link to [Live programming](live-programming.md).

Mention that the names in `otium.core` can't be changed, but that a namespace
can define its own function with the same name. Link to
[Namespaces](namespaces.md) for private definitions and to
[Dynamic params](params.md) for settings that a caller overrides.
