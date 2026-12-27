---
title: "Foreign functions"
prompt: |
  Write a guide to calling C from Otium, for a programmer who knows some Lisp and
  a little C and is learning Otium. They should come away able to call functions
  in a C library from Otium, pass memory to them and clean it up, and know what
  Otium can't check for them.
---

## Cover

Open with when to use this: a C library already does the job. Say that Otium
knows only what the reader tells it about a C function, so a wrong description
can crash the program instead of raising an error.

Then, in order:

1. A first call: open a library, describe one function and call it. Use a
   function from the C library, and open it with `c-library`, which finds it on
   any system. Then say how to name another library, on macOS and on Linux.
2. Describing a function: how C types map to Otium's, in a short table of the
   common ones. Cover the flag for calls that may block, and say that a foreign
   call holds up every thread. Link to [Concurrency](concurrency.md).
3. Strings in and out.
4. Memory that C fills in: allocate it, pass it, read it and free it, with the
   cleanup in a `defer`. Link to [Errors and recovery](errors.md). Say who has
   to free what.
5. A struct, by its fields.
6. A function with `...` in its prototype, in one short example.
7. When a call fails: errors that Otium raises, and results the reader has to
   check, as in C.
8. Declaring many functions of one library at once with `defbindings`.

End with one or two sentences on where this works: the desktop builds have it,
the browser and embedded builds don't. Mention callbacks and unions as things
the reference covers.
