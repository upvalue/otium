---
title: "Concurrency"
prompt: |
  Write a guide to running work concurrently in Otium for a programmer who knows some
  Lisp and is learning Otium. They should come away knowing when to use a thread and when to use an actor,
  and what happens when one fails. Say plainly that threads take turns on one
  native thread, so they help with waiting, not with using more cores.
---

## Theme

The examples run an alchemist's workshop, one piece at a time, and keep the
same names through the page:

- The alchemist has one pair of hands and many cauldrons. While one potion
  simmers, they can tend another. Use this once, near the top, to explain
  why threads help with waiting and not with computing.
- `brew` takes a while and gives back a potion. Keep the waits to a few
  hundredths of a second.
- `boil-over` ruins a cauldron with an error.
- `storeroom` is an actor that keeps count of the herbs, and `keeper` is the
  running one. It takes deliveries, and hands out herbs on request until one
  runs out.
- A fire in the storeroom ends the actor.

A short line of story before an example is fine; it should never hide what
the code does. No jokes in the code. Keep each example short.

## Cover

Open with the problem: a program that waits for a timer, a file or a reply
shouldn't have to stop everything else. Then say what a thread is, what an
actor is, and how they relate.

Then, in order, answer the reader's questions:

1. How do I start work and get its result? Show two brews at once.
2. What lets other threads run, and what holds them all up? What do I do about
   values that threads share?
3. What happens when a thread fails, and who finds out? How do I put a time
   limit on a piece of work, stop waiting for a thread, or stop the thread
   itself? Make clear which of these leave the work running.
4. How do I run something later, or every so often, and call it off?
5. How do I run several brews that make one recipe, and what happens to the
   rest when one boils over?
6. How do I write an actor, send it messages and get replies? Link to
   [Pattern matching](matching.md).
7. What happens when an actor fails? Separate a request that goes wrong from
   the actor itself ending. Say what a waiting caller sees, how long it waits,
   and how to be told that an actor has ended.

End with a short section on which to reach for.

Link to [Errors and recovery](errors.md) where failures come up. Leave out the
lower-level tools for coordinating threads beyond a simple lock.
