# ✨ Sockets

Use [otium.socket](/reference/otium.socket/) when your program needs to speak to
another program that has its own protocol, or when you want two programs of your
own to exchange data directly. For web APIs and HTTP servers, use [HTTP
requests](http.md). To expose a program's state so other tools can inspect or
change it, [Serving files over 9P](ninep.md) is often less work.

A socket is an endpoint for a two-way byte connection. One program opens a
listening socket at an address and waits for clients; another connects to that
address. Once connected, both sides read and write bytes until one closes its
end.

The examples on this page build the ticket desk of a bakery: a client sends a
customer's name on a line, and the desk answers with a line holding the next
ticket number. In practice the server and client would be two separate programs.
Here they run in one program on two threads from
[otium.thread](/reference/otium.thread/), so you can type the examples in order
and run them yourself.

## Addresses

Every address is a string that starts with the kind of socket:

- `"unix:/tmp/bakery.sock"` names a Unix socket at a file path, for programs
  running on the same machine.
- `"tcp:127.0.0.1:4040"` or `"tcp:localhost:4040"` names a TCP host and port.
- `"tcp:[::1]:4040"` puts an IPv6 address in square brackets before the port.

A TCP host must be a numeric IP address or `localhost`. Looking up other
hostnames is left out because DNS lookup would stall every thread in the
process.

## One exchange

A server opens a listener with
[`socket/listen`](/reference/otium.socket/#listen) and waits for a client with
[`socket/accept`](/reference/otium.socket/#accept), which returns a separate
socket for that client. The client reaches the listener with
[`socket/connect`](/reference/otium.socket/#connect). Both sides transfer data
with [`socket/send!`](/reference/otium.socket/#send!) and
[`socket/receive!`](/reference/otium.socket/#receive!), and release their
sockets with [`socket/close!`](/reference/otium.socket/#close!).

Sockets move bytevectors rather than strings. Convert text to UTF-8 bytes with
[`string->utf8`](/reference/otium.core/#string->utf8) before sending, allocate a
bytevector with [`make-bytevector`](/reference/otium.core/#make-bytevector) to
receive into, and decode only the `n` bytes that arrived with
[`utf8->string`](/reference/otium.core/#utf8->string):

```otium
(require otium.socket :as socket)
(require otium.thread :as thread)

(def address "unix:/tmp/bakery.sock")

(let ((listener (socket/listen address))
      (server (thread/spawn
                (fn ()
                  (let ((client (socket/accept listener))
                        (buf (make-bytevector 64))
                        (n (socket/receive! client buf))
                        (name (utf8->string buf 0 n)))
                    (socket/send! client (string->utf8 (str "#1 " name)))
                    (socket/close! client)))))
      (s (socket/connect address))
      (buf (make-bytevector 64)))
  (socket/send! s (string->utf8 "Ada"))
  (let ((n (socket/receive! s buf))
        (reply (utf8->string buf 0 n)))
    (socket/close! s)
    (thread/join server)
    (socket/close! listener)
    reply))
;; => "#1 Ada"
```

The listener is opened before [`thread/spawn`](/reference/otium.thread/#spawn)
starts the server thread so the address already exists by the time the client
calls `socket/connect`. Waiting on a socket parks only the calling thread, so
the server thread and the main thread run side by side until
[`thread/join`](/reference/otium.thread/#join) waits for the server to finish.

## Messages on a stream

The exchange above worked because `"Ada"` is tiny and arrived in a single
`socket/receive!`, yet relying on that is the most common socket bug.

A stream socket carries an unbroken sequence of bytes with no message
boundaries. The operating system and the network are free to split or merge
whatever you send:

- One `socket/send!` of `"#1 Ada"` can arrive across two `socket/receive!`
  calls, `"#1 "` first and `"Ada"` next.
- Two separate `socket/send!` calls of `"Ada"` and `"Ben"` can arrive together
  in one `socket/receive!` as `"AdaBen"`.

`socket/send!` loops internally until every byte you gave it has been handed to
the system. `socket/receive!` returns as soon as any bytes are ready, so the
count it returns can be smaller than the bytevector you passed in.

Because the socket cannot tell you where one message stops and the next begins,
both sides have to agree on a rule. Binary protocols often put a byte length
ahead of each message (see [otium.bytes](/reference/otium.bytes/)). Text
protocols usually end each message with a newline character (byte `10`).

For the bakery desk, each request and reply is one line ending in `\n`:

```otium
(def (send-line! s text)
  (socket/send! s (string->utf8 (str text "\n"))))

(def (receive-line s)
  (let ((one (make-bytevector 1)))
    (let loop ((line (make-bytevector 0)))
      (let ((n (socket/receive! s one)))
        (cond
          ((= n 0)
           (if (= (bytevector-length line) 0)
               nil
               (utf8->string line)))
          ((= (bytevector-u8-ref one 0) 10)
           (utf8->string line))
          (else
           (loop (bytevector-append line one))))))))
```

`receive-line` reads one byte at a time until it sees `\n` or until
`socket/receive!` returns `0`, which means the other side closed the connection.
A high-traffic server would read larger chunks into a buffer to avoid a call per
byte, while reading one byte keeps the function small and never swallows bytes
that belong to the next line.

With both sides using lines, a name sent in pieces is still reassembled into one
message:

```otium
(let ((listener (socket/listen address))
      (server (thread/spawn
                (fn ()
                  (let ((client (socket/accept listener))
                        (name (receive-line client)))
                    (send-line! client (str "#1 " name))
                    (socket/close! client)))))
      (s (socket/connect address)))
  (socket/send! s (string->utf8 "Ad"))
  (socket/send! s (string->utf8 "a\n"))
  (let ((reply (receive-line s)))
    (socket/close! s)
    (thread/join server)
    (socket/close! listener)
    reply))
;; => "#1 Ada"
```

## A server for many clients

A real ticket desk serves more than one customer at a time. The usual shape is
an accept loop that spawns a thread for each incoming connection, so a slow
client waiting between lines cannot stall the others.

Two details keep the server tidy:

- Wrap each socket in [`with`](/reference/otium.core/#with). Sockets close
  automatically when `with` exits, whether the handler finishes normally or
  raises an error.
- Keep reading in a loop until `receive-line` returns `nil`. When the client
  closes its socket, `socket/receive!` returns `0`, `receive-line` returns
  `nil`, and the handler leaves `with` and closes its end too.

```otium
(def (start-desk listener)
  (let ((next 0))
    (def (handle client)
      (with ((c client))
        (let loop ()
          (let ((name (receive-line c)))
            (when name
              (set! next (+ next 1))
              (send-line! c (str "#" next " " name))
              (loop))))))
    (thread/spawn
      (fn ()
        (try
          (let loop ()
            (let ((client (socket/accept listener)))
              (thread/spawn handle client)
              (loop)))
          (catch ((type-pred 'socket-error) e)
            (unless (eq? (e :reason) :closed)
              (error e))))))))

(with ((listener (socket/listen address)))
  (start-desk listener)
  (with ((a (socket/connect address))
         (b (socket/connect address)))
    (send-line! a "Ada")
    (let ((first (receive-line a)))
      (send-line! b "Ben")
      (let ((second (receive-line b)))
        (send-line! a "Cam")
        [first second (receive-line a)]))))
;; => ["#1 Ada" "#2 Ben" "#3 Cam"]
```

Both `a` and `b` stay open at the same time while their requests interleave.
When the outer `with` closes `listener`, the blocked `socket/accept` wakes up
with a `:closed` error and the accept loop exits cleanly. See
[Concurrency](../guide/concurrency.md) for more on managing threads, sharing
state with locks, and thread groups.

## Letting the system choose a TCP port

Picking a fixed TCP port can collide with another program, especially in tests
or when running several instances. Pass port `0` to `socket/listen` to let the
operating system choose a free port, then call
[`socket/local-address`](/reference/otium.socket/#local-address) to get the
address with the assigned port:

```otium
(with ((listener (socket/listen "tcp:localhost:0")))
  (let ((where (socket/local-address listener)))
    (start-desk listener)
    (with ((s (socket/connect where)))
      (send-line! s "Ada")
      [where (receive-line s)])))
;; => ["tcp:127.0.0.1:46457" "#1 Ada"]
```

The port number in the first element changes each run. Passing `where` to a
client connects to whichever port the system assigned.

## When it goes wrong

Socket operations raise conditions of type `'socket-error` with a `:reason`
keyword that tells you what failed. Catch them with
[`try`](/reference/otium.core/#try) and
[`type-pred`](/reference/otium.core/#type-pred):

- Nobody is listening: `:refused` on TCP, or `:not-found` on a Unix socket whose
  path does not exist.
- The address is already taken: `:in-use` from `socket/listen`.
- Other common reasons are `:disconnected` when the other side drops the
  connection during a send, `:closed` when using a socket that was closed, and
  `:address` for a malformed address string.

Socket calls wait as long as needed. To stop waiting when a peer stays silent,
wrap the call in [`thread/with-timeout`](/reference/otium.thread/#with-timeout)
and catch [`thread/timeout?`](/reference/otium.thread/#timeout?):

```otium
(def (connect-or-reason addr)
  (try
    (with ((_ (socket/connect addr)))
      :connected)
    (catch ((type-pred 'socket-error) e)
      (e :reason))))

;; Missing Unix socket
(connect-or-reason "unix:/tmp/no-such-bakery.sock")
;; => :not-found

;; Closed TCP port
(let ((closed (with ((listener (socket/listen "tcp:localhost:0")))
                (socket/local-address listener))))
  (connect-or-reason closed))
;; => :refused

;; Address already taken
(with ((listener (socket/listen "tcp:localhost:0")))
  (let ((where (socket/local-address listener)))
    (try
      (socket/listen where)
      (catch ((type-pred 'socket-error) e)
        (e :reason)))))
;; => :in-use

;; No reply in time
(with ((listener (socket/listen "tcp:localhost:0")))
  (let ((where (socket/local-address listener))
        (silent (thread/spawn (fn () (socket/accept listener)))))
    (with ((s (socket/connect where)))
      (let ((result
              (try
                (thread/with-timeout 0.05
                  (receive-line s))
                (catch (thread/timeout? _)
                  :timed-out))))
        (socket/close! (thread/join silent))
        result))))
;; => :timed-out
```

See [Errors and recovery](../guide/errors.md) for more on catching and handling
conditions.

## Access, encryption, and cleanup

Who can connect depends on the address:

- On a Unix socket, `socket/listen` restricts the socket file so only the same
  OS user can connect.
- On TCP, anyone who can reach that host and port can connect. Listen on
  `127.0.0.1` or `localhost` to stay local to the machine; listening on
  `0.0.0.0` exposes the port to the network.

Nothing sent over `otium.socket` is encrypted. Avoid sending secrets over an
untrusted network on a raw TCP socket, or use a protocol that adds TLS, such as
[HTTP requests](http.md) over HTTPS.

Always close listening sockets when your program exits, either with `with` or
`socket/close!`. Closing a Unix listener also deletes its socket file from disk.

<!-- generated from sockets.md.spec sha256:084befde7ebda2516f1f039b19457d4e59d06307fd5edb3b99700f98ca92361e -->
