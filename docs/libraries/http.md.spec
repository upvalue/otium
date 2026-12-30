---
title: "HTTP requests"
prompt: |
  Write a guide to making HTTP requests with `ext.http`, for a programmer who knows
  some Lisp and is learning Otium. They should come away able to fetch and send JSON,
  tell the two kinds of failure apart, read a response as it arrives, and make several
  requests at once.
---

## Theme

The examples use the web service of a lighthouse keepers' society, at
`https://lights.example.com`: it lists lighthouses, takes reports of lamps that are
out, and has a stream of events. Say once that the address is made up, and to replace
it with a real one.

Never send a request to the internet to check an example. Check them against a small
server in the same program, which answers on `tcp:127.0.0.1:0` with `otium.socket`,
and don't show that server on the page. Show results as comments, from what it
answered.

## Cover

Open with the common case: fetch some JSON and use it, in a few lines.

Then, in order:

1. `fetch` and the response: its status, headers, and body as text, JSON or bytes.
   Query parameters as a table.
2. Sending: JSON, a form, other methods, and headers such as a token.
3. Two kinds of failure. A 404 is still a response, so test it with `ok?`. Not getting
   one at all raises an error; show catching it and its `:reason`. Link to
   [Errors and recovery](../guide/errors.md).
4. Time limits, and that there is one to set. Explain the difference between a limit
   on the whole request and one on silence.
5. Reading a response as it arrives with `open` in `with`: a large body line by line
   through the port in `:body`, and server-sent events with `read-event`. Link to
   [Files and I/O](../guide/io.md) for ports.
6. Several requests at once with threads. Waiting for a server holds up only the
   thread that waits. Link to [Concurrency](../guide/concurrency.md).

End with what it doesn't do, in a sentence or two: check the source for the list. This
library only makes requests; there is no HTTP server. For language models, link to
[Language models](llm.md).
