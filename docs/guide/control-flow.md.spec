---
title: "Control flow"
prompt: |
  Write a guide to branching and sequencing in Otium, for a programmer who knows
  some Lisp and is learning Otium. They should come away knowing which
  conditional to reach for and what each returns, remembering that only `nil` and
  `#f` are false and that an `if` without an else returns `nil`.
---

## Theme

The examples run a lighthouse: how dark it is, whether there is fog, and how
many ships are near decide what the keeper does. Use the same names through the
page.

## Cover

Open by saying that these are all expressions: each returns a value, so a
branch can go anywhere a value can. Say what counts as false, with a link to
[Values and types](values.md).

Then, in order:

1. `if`, and what it returns without an else.
2. `when` and `unless`, for one branch with several steps.
3. `cond` for a chain of tests, and `case` for comparing one value against
   constants.
4. `and` and `or`. They stop early and return the deciding value, so `or`
   gives a fallback. Say when that fallback is wrong: `#f` is replaced as well
   as `nil`.
5. `begin` for several steps where one expression is expected. Say that
   function bodies, `when` and `let` don't need it.
6. `while` in one short example, with a link to [Loops](loops.md) for
   everything else.

End with a short section on which to reach for. Point to
[Pattern matching](matching.md) for choosing by the shape of a value.
