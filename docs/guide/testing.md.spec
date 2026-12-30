---
title: "Testing"
prompt: |
  Write a guide to testing Otium code, for a programmer who knows some Lisp and is
  learning Otium. They should come away able to write tests for their own
  namespaces with `otium.test`, run them, and read a failure.
---

## Theme

The examples test a small namespace that works out bus fares. Use the same
names through the page.

## Cover

Open by saying that a test is an ordinary program: it runs checks, and exits
with an error status at the first one that fails, so any script can run it.

Then, in order:

1. The namespace to test, in its own file, and a test file that requires it.
   Show where the files go and the command to run the test. Put the test in a
   directory named `test`, not `tests`, which is where Otium's own tests are.
2. `check` with a label, and `report` at the end.
3. A failing check: show what it prints and how to read it. Say that the
   program stops there, so later checks don't run.
4. Checking that something raises an error with `fails?`, and checking which
   error with `try`.
5. What `check` compares. Tables, records and class instances are only equal
   to themselves, so show how to check one by its fields.
   Link to [Values and types](values.md).
6. Testing code that prints or reads: capture the output, or pass in a string
   to read from. Link to [Files and I/O](io.md).

Point to [User interface](../libraries/ui.md) for testing a UI. `just test` runs Otium's own
tests, not the reader's, so leave it out.
