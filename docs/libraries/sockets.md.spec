---
title: "Sockets"
prompt: |
  Write a guide to talking to other programs over sockets with `otium.socket`, for a
  programmer who knows some Lisp and is learning Otium. They should come away able to
  write a small server and a client for it, on a Unix socket or TCP, and knowing why a
  program has to say where one message ends and the next begins.
---

## Theme

The examples run the ticket desk of a bakery: a client sends the name of a customer on a
line, and the desk answers with a line that has the next number. Server and client run in
one program, on two threads, so that a reader can type them in order. Say that they
would usually be two programs.

## Cover

Open with when to use this: to speak to a program that has its own protocol, or to let
two programs of your own talk. For the web, link to [HTTP requests](http.md). To show
a program's state to others, [Serving files over 9P](ninep.md) may be less work.

Then, in order:

1. Addresses, as text: `unix:` with a path for programs on one machine, and `tcp:` with a
   host and port. A TCP host is a number or localhost.
2. One exchange: listen, accept, connect, send and receive. A socket carries bytes, so
   text has to be turned into bytes and back.
3. A socket is a stream without messages: what was sent at once can arrive in pieces.
   Write a small function that reads one line, and use it on both sides. Give this
   room, since it is the mistake people make.
4. A server for many clients: a thread for each connection, and `with` to close it when
   the client leaves. How to tell that the other side has finished. Link to
   [Concurrency](../guide/concurrency.md).
5. Letting the system choose a TCP port, and finding out which it chose.
6. When it goes wrong: nobody is listening, the address is taken, or no answer comes in
   time. Catch the error and use its `:reason`; use `thread/with-timeout` for the last.
   Link to [Errors and recovery](../guide/errors.md).

End with who can connect: only the same user on a Unix socket, and anyone who can reach
the address on TCP. Nothing is encrypted. Close the listener when done.
