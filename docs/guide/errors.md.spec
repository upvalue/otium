---
title: "Errors and recovery"
prompt: |
  Write a guide to handling errors in Otium, for a programmer who knows some Lisp
  and is learning Otium. They should come away able to raise and catch errors,
  clean up reliably, and understand when recovering at the point of the error
  with restarts is worth it over catching it further up. Point out that this
  works like Common Lisp's condition system rather than Scheme's `guard`.
---

## Theme

The examples load a shipment of numbered crates, where some labels can't be
read. Use the same names through the page. If an example
reads a file, write that file in the example first.

## Cover

Open with what a condition is: a value, normally a table, that describes what
went wrong. Raising one looks for code that wants to deal with it.

Then, in order:

1. Raising an error, first with just a message, then with a table that has a
   `:type` and more keys for the code that catches it.
2. Catching errors with `try`: every error, or only one type. Read the message
   and the other keys from the condition. Say that a type which isn't caught
   carries on to the code further up. Mention that errors from Otium itself,
   such as a missing file, are caught the same way.
3. Cleaning up: `with` for things that are closed, `defer` for anything else.
   Both run whether the body returns or fails.
4. Recovering where the error happened. Explain the problem first: by the time
   `try` catches an error, the work in progress is gone, so one bad label ends
   the whole shipment. Then show the same shipment with `restart-case` offering
   to skip or replace a crate, and `handler-bind` choosing which. Make clear
   who does what: the code that hits the problem offers the choices, and the
   code further up picks one.
5. Which to reach for. `try` is right most of the time.

Link to [Concurrency](concurrency.md) for errors in threads, to
[Files and I/O](io.md) for files, and to [Lint and diagnostics](lint.md) for
reading an error report. Leave out error codes, registering a hierarchy of
condition types, and asking which restarts are available.
