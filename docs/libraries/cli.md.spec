---
title: "Command-line programs"
prompt: |
  Write a guide to writing command-line programs with `otium.cli`, for a programmer who
  knows some Lisp and is learning Otium. They should come away able to describe the
  arguments of a program, get checked values from them, and add subcommands, with help and
  error messages that come from the description.
---

## Theme

The examples build `water`, a program that keeps track of when the houseplants were
watered. It starts by printing a schedule for one plant and gains subcommands. Give the
finished program once, so that a reader can save it as `water.ot` and run it.

## Cover

Open with the idea: a program describes its arguments as data, and the library reads
them, checks them, and writes the help.

Then, in order:

1. The smallest program: a description with one argument, a `main` that gets the values,
   and `cli/run`. Give the namespace an alias. How to run it with arguments, which go
   after `--`. What `main` returns is the exit status, so end with `0`.
2. What the reader gets without writing it: `--help`, and a clear message and exit status
   2 for a mistake. Show both, as they are printed.
3. Options with a value, flags that are on or off, and counters such as `-vv`. Long and
   short names. Defaults, and what a missing option gives.
4. Checking values: whole numbers and numbers, a range, a set of choices, and a function
   of your own that converts the text. Say how a function's own error reaches the user,
   or doesn't: try it.
5. Arguments that can be given more than once, and required options.
6. Subcommands, how `main` finds out which was used, and options that work before and
   after the subcommand.
7. Testing: `cli/parse` takes a list of strings and doesn't exit, so a test can check what
   comes out. Link to [Testing](../guide/testing.md).

The description is quoted, so nothing in it is evaluated. Show how to put a computed value
or a function in it. Running lint on `examples/greet.ot` is not part of this page, but that
file is a good example to look at. To run other programs, link to
[Running other programs](commands.md).

For the parts of the page that show the command line, pass run_otium the arguments.
