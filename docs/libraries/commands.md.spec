---
title: "Running other programs"
prompt: |
  Write a guide to running other programs from Otium with `otium.command`, for a
  programmer who knows some Lisp and is learning Otium. They should come away able to
  get what a program prints, tell why one failed, show output while a program works,
  and limit how long it may take.
---

## Theme

The examples help a band put its recordings in order, by running small programs that
every Unix system has, such as `ls`, `sort`, `wc`, `uname` and `sh`. An example that reads
a file must have written it first, in a temporary directory.

## Cover

Open with the two functions: `output` when you want what a program prints, and `run` when
you want to watch it or decide for yourself what its exit status means.

Then, in order:

1. `output`, and splitting what it returns into lines.
2. A command is an array and no shell reads it. So a file name with spaces or quotes is
   safe as it is, and `*`, `|` and `$HOME` mean nothing. Say how to ask for a shell when
   you want one, and why not to put someone else's text in that string.
3. When it fails: `output` raises an error, with the status and what the program printed.
   A program that doesn't exist is an error too, for `run` as well. Link to
   [Errors and recovery](../guide/errors.md).
4. `run`: output as it arrives, errors kept apart, and the table it returns. Match on
   the exit status, a signal or a timeout. Link to
   [Pattern matching](../guide/matching.md).
5. A time limit, and running in another directory.
6. Several at once with threads. Waiting holds up only the thread that waits. Stopping
   the thread stops the program. Link to [Concurrency](../guide/concurrency.md).

Say that a program gets no input and no terminal, so this isn't the way to start an
editor or answer a question that a program asks. For arguments given to your own program,
link to [Command-line programs](cli.md).
