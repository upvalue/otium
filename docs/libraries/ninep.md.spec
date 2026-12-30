---
title: "Serving files over 9P"
prompt: |
  Write a guide to serving and reading files over 9P2000 with
  `otium.ninep.server` and `otium.ninep.client`, for a programmer who knows some
  Lisp and is learning Otium. They may never have heard of 9P. They should come
  away knowing why a program would show its state as files, and able to serve a
  small tree and read it from Otium and from another program.
---

## Theme

The examples run a greenhouse: its temperature, notes about its plants, and a
journal of what happens there.

## Cover

Open with what 9P is, in a sentence or two, and the problem: other programs want
to look inside a running one, and files are an interface that they already have.
Say early that both the server and the client only read files so far.

Then, in order:

1. A tree with one file, served on the Unix socket `/tmp/greenhouse.sock`. The
   function behind a file runs when a client opens it, so the file is always current.
2. Reading it: from Otium with the client, and from a shell with plan9port's `9p`,
   as in `9p -a 'unix!/tmp/greenhouse.sock' read temperature`.
3. Directories: a table, or a function that returns one when what is there changes.
4. When something goes wrong: the client gets the server's message as an error.
   Link to [Errors and recovery](../guide/errors.md).
5. A file that waits, for a journal that is read as it is written: a class that
   is a `ninep/File`, with methods for `open` and `read-at`. Requests run on threads
   of their own, so it needs a lock. Read it with `client/open` and
   `client/read-at`, since it has no end, and put a time limit on a read. Link to
   [Concurrency](../guide/concurrency.md) and [Records and
   classes](../guide/classes.md).
6. Addresses and who can connect. There is no authentication: the user's name is
   only what the client says. Unix sockets for one machine; think before using
   TCP. Link to [Sockets](sockets.md).
7. Keeping a program that only serves running, and stopping a server.

A server keeps the root function it was given. When an example changes the tree, say
that the server has to be started again, or build the tree so that it needn't be.

Leave out the messages of the protocol, fids, tags and `otium.ninep.message`.
