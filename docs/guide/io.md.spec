---
title: "Files and I/O"
prompt: |
  Write a guide to reading and writing files and text in Otium, for a programmer
  who knows some Lisp and is learning Otium. They should come away knowing what a
  port is, how to read and write files and strings, and how to work with paths
  and directories. Point out that, unlike Scheme's, `display` does not take a
  port.
---

## Theme

The examples keep the log of a small boat: a line for each day at sea, in a
text file. Use the same names through the page. Any file an example reads must
have been written by an earlier example, so that a reader can type them in
order.

## Cover

Open with the problem ports solve before saying what they are. A program reads
and writes text in many places: files, the terminal, strings it is building.
Ports give all of these one interface, so a function that writes to a port works
the same for any of them, and can be tested against a string. Reading through a
port also lets a program work through a large file a piece at a time. The reader
should understand why they'd pass a port around before the first example.

Then, as one piece of work that builds up:

1. Writing and reading a whole file at once, for when it is small.
2. Opening a file with `with`, so that it is closed when the body ends, even
   after an error. Read it line by line until the end-of-file object. Say how to
   test for that object, and that it isn't `nil`.
3. Writing to a file through a port, and adding to the end of one that exists.
   Say plainly that opening a file for output replaces what was in it unless
   you ask otherwise.
4. `println`, `display` and `write`: which is for people and which is for code
   to read back. They go to the current output port; `display-to` and
   `write-to` take a port.
5. Ports on strings: read from one, and capture what a function prints. The
   current output port is a param, so a caller can send output elsewhere
   without changing the function. Link to [Dynamic params](params.md).
6. Paths and directories: join parts of a path with `otium.path` instead of
   gluing strings, list a directory, check whether a file exists, and make a
   directory with `otium.file`. One example that goes over the logs in a
   directory.
7. When a file can't be opened: catch it and use the path from the condition.
   Link to [Errors and recovery](errors.md).

End with three short sections:

- JSON: write a table to a file and read it back. Keys must be strings, and
  JSON `null` is `json/null`, not `nil`.
- Running another program with `otium.command`: get what it prints, in one
  example.
- Binary data: one or two sentences saying that ports for bytes exist, with a
  link to the reference.

Link to [Testing](testing.md) for testing code that reads or prints.
