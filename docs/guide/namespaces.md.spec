---
title: "Namespaces"
prompt: |
  Write a guide to organising code into namespaces in Otium, for a programmer who
  knows some Lisp and is learning Otium. They should come away able to split a
  program across files, require one namespace from another, and keep helpers
  private. Point out that a namespace's name must match its file path, as in
  Clojure.
---

## Theme

The examples split a small library program across files: a catalogue of books, a
module for loans, and a main program. Use the same names through the page.

## Cover

Show the files and where each goes before explaining them, so the reader has
the whole program in view. Give each example its file name.

Then, in order:

1. `ns`, and how a name such as `library.loans` leads to a file.
2. `require` with `:as`, and `:refer` for a few names used often. Prefer `:as`,
   because the reader of the code can see where a name comes from. Show the
   form that puts the requires inside `ns`.
3. Where Otium looks for files: `project.ot` with a `paths` line for a
   project, and `-L` for a single run. Show how to run the program each way.
4. `def-` for helpers. Find out what it stops and what it doesn't, and don't
   claim more than that.
5. Using a name that `otium.core` already has: a namespace can define its own.
6. A file is loaded once, however many others require it. References between
   namespaces are live, with a link to
   [Live programming](live-programming.md) for loading a file again.

Run the example as separate files, with both `project.ot` and `-L`.
