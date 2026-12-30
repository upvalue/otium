---
title: "Libraries"
prompt: |
  Write a short page that introduces the libraries that come with Otium, for a
  programmer who knows some Lisp and is learning Otium. They should come away
  knowing what is available without a `require`, how `otium.*` differs from
  `ext.*`, and which library to look at for a job.
---

## Cover

1. The core language, `otium.core`, is always there. Everything else is a
   library, loaded with `require`. One example with an alias. Link to
   [Namespaces](../guide/namespaces.md).
2. The two prefixes: `otium.*` works with nothing else installed, and `ext.*` may
   need another library. Say what each `ext` library named on this page needs.
3. The libraries grouped by what they are for, one line each. Link to its guide in
   this section when there is one, and otherwise to the reference. Name a library
   that has neither without a link.
4. Threads, tests and foreign functions are libraries too, and are covered in the
   language guide. Link to [Concurrency](../guide/concurrency.md),
   [Testing](../guide/testing.md) and [Foreign functions](../guide/ffi.md). JSON,
   paths and files are in [Files and I/O](../guide/io.md).

Leave out the compiler, the tools behind the command line, WebGPU, Ghostty, PTYs,
and modules that only other libraries use. Keep it to one screen or two.
