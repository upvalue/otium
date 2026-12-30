---
title: "Random numbers and UUIDs"
prompt: |
  Write a guide to random numbers and UUIDs in Otium, for a programmer who
  knows some Lisp and is learning Otium. They should come away able to make
  random choices with `otium.random`, name things with `otium.uuid`, and know when
  to use a tagged UUID.
---

## Theme

The examples run a village raffle: tickets are sold, winners are drawn, and each
ticket and prize needs a name that no other has. Use the same names through the
page. Results differ on every run, so say so once near the top, and mark the
results shown as examples.

## Cover

Open with the two problems: picking something nobody can predict, and naming
something without asking a central counter for the next number. The second is
solved with the first, which is why they share a page.

Then, in order:

1. Random numbers: an integer below a limit, an integer in a range, and a float.
   Say that the end of a range is left out, as in `range`.
2. Choosing one thing from a list or array, and shuffling one. Shuffling gives a
   copy. Draw the winners by shuffling and taking the first few.
3. Where the numbers come from: the operating system, so they are fit for
   passwords and secret links. Random bytes are what to use for those. There is
   no seed, so a run can't be repeated; for a test, pass in the function that
   chooses.
4. UUIDs with `otium.uuid`. Explain the choice between `v7` and `v4` in terms of
   what the reader wants: sorting by time, or not showing the time. Show how to
   read a UUID that came from elsewhere.
5. Tagged UUIDs: the same thing in a shorter form that says what it names. Make
   one and show what it looks like. Say what the tag is for: a person reading a
   log can tell a ticket from a prize, and a function can refuse the wrong kind.
   Show that check.
6. Going between a tagged UUID and the usual form, with a database that stores
   UUIDs as the reason.
7. When text isn't a UUID, tagged or not: test it first, or catch the error. Link to
   [Errors and recovery](../guide/errors.md).

Say plainly that a `v7`, tagged or not, shows when it was made and isn't a secret, so
knowing one should never be enough to get at something.

End with a short section on which to reach for. Then one sentence on where this
works: the desktop builds have it, the browser and embedded builds don't.

Name TypeID once, as the format tagged UUIDs follow, for readers who need to read
them in another language. Leave out how the bits are laid out.
