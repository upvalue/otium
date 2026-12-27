---
title: "Pattern matching"
prompt: |
  Write a guide to unpacking data with `match` in Otium, for a programmer who
  knows some Lisp and is learning Otium. They should come away able to replace a
  chain of `get`s and `cond` tests with one `match` that both checks the shape of
  a value and names its parts.
---

## Theme

The examples sort the messages that reach a harbour master: ships arriving,
ships leaving, storm warnings. Each message is a table with a `:kind`. Use the
same names through the page.

## Cover

Open with the same small function written twice, first with `cond` and `get`,
then with `match`, so the reader sees what it saves. Say how a clause is read:
a pattern, then what to do when it fits. The first clause that fits is used.

Then, in order:

1. Patterns for one value: a name matches anything and binds it, `_` matches
   anything and ignores it, and constants and quoted symbols match themselves.
   Warn that a bare name never compares against a variable of that name, and
   show `==` for that.
2. Tables: which keys must be there, and that extra keys are fine. Patterns
   inside patterns.
3. Lists and arrays, and matching the rest of a list. Say what an array
   pattern can't do with the rest.
4. Extra conditions with `:when`, and accepting one of several values with
   `or`.
5. When nothing fits, `match` raises an error. Say when to add a last `_`
   clause and when it is better to let it fail.

End with one worked example that puts these together. Mention that `receive`
takes the same patterns, with a link to [Concurrency](concurrency.md).
