# ✨ HTTP requests

The [ext.http](/reference/ext.http/) library makes HTTP and HTTPS requests. You
can fetch and send JSON, inspect statuses and headers, stream large bodies or
server-sent events as they arrive, and run several requests at once in threads.

The examples below talk to a made-up web service for a lighthouse keepers'
society at `https://lights.example.com`; replace that address with a real one
when you try them.

The common case takes a few lines: call [`fetch`](/reference/ext.http/#fetch)
and parse the body with [`json`](/reference/ext.http/#json).

```otium
(require ext.http :as http)

(def base "https://lights.example.com")

(let ((lights (http/json (http/fetch (str base "/lights")))))
  (map (fn (light) (light "name")) lights))
; => ["Eddystone" "Bell Rock"]
```

## Fetching a response

`http/fetch` sends a request, reads the entire body, and returns a
[`Response`](/reference/ext.http/#Response). You read its fields by calling it
with a keyword: `:status` is the numeric HTTP status code, `:headers` is a table
of lowercase header names, and `:url` is the final URL after any redirects.

To look up a single header without worrying about letter case, use
[`header`](/reference/ext.http/#header), which accepts a string or keyword and
returns `nil` if the header is absent. Pass query parameters as a table under
`:query`; `ext.http` URL-encodes the keys and values for you.

```otium
(let ((response (http/fetch (str base "/lights") {:query {:region "north" :limit 2}})))
  [(response :status)
   (http/header response :content-type)
   (length (http/json response))])
; => [200 "application/json" 2]
```

Because `http/fetch` buffers the body before returning, you can read it as
parsed JSON with `http/json`, as a UTF-8 string with
[`text`](/reference/ext.http/#text), or as a raw bytevector with
[`bytes`](/reference/ext.http/#bytes).

```otium
(http/text (http/fetch (str base "/notice")))
; => "Fog expected along the northern coast."

(bytevector-length (http/bytes (http/fetch (str base "/charts/north.png"))))
; => 8
```

## Sending data and headers

Pass an options table as the second argument to `http/fetch` to send a body,
choose a method, or add headers.

- `:json` encodes an Otium value as JSON and sets `content-type` to
  `application/json`.
- `:form` encodes a table as a URL-encoded form
  (`application/x-www-form-urlencoded`).
- `:body` sends a string or bytevector as it is.

When you include a body, the method defaults to `:post`; without one, it
defaults to `:get`. Pass `:headers` as a table of strings or keywords to send
headers such as an authorization token.

```otium
(def token "Bearer keeper-42")

(let ((response (http/fetch (str base "/outages")
                            {:json {"light" "Eddystone" "lamp" "main"}
                             :headers {:authorization token}})))
  [(response :status) (http/json response)])
; => [201 {"id" 17 "recorded" #t}]
```

Set `:method` to a keyword or string such as `:put`, `:patch`, or `:delete` for
other HTTP methods.

```otium
((http/fetch (str base "/lights/eddystone/status")
             {:method :put
              :form {:state "lit" :note "spare lamp fitted"}
              :headers {:authorization token}})
 :status)
; => 200
```

## Two kinds of failure

An HTTP request can fail in two ways, and `ext.http` keeps them separate.

First, the server may answer with an error status such as `404` or `500`. That
is still a valid HTTP response, so `http/fetch` returns it normally. Test the
status with [`ok?`](/reference/ext.http/#ok?), which is `#t` for statuses from
200 to 299.

```otium
(let ((response (http/fetch (str base "/lights/atlantis"))))
  [(http/ok? response) (response :status)])
; => [#f 404]
```

Second, the request may fail to get a response at all, for example because of a
malformed URL, a connection failure, a TLS error, too many redirects, a dropped
connection, or a timeout. Those raise an `http-error` condition. Catch it with
[`try`](/reference/otium.core/#try) and [`error?`](/reference/ext.http/#error?),
then check `(problem :reason)`, which is one of `:url`, `:resolve`, `:connect`,
`:tls`, `:timeout`, `:redirects`, or `:transfer`.

```otium
(try
  (http/fetch "not-a-url")
  (catch (http/error? problem)
    [(problem :reason) (condition-message problem)]))
; => [:url "http: expected an http or https URL, got not-a-url"]
```

See [Errors and recovery](../guide/errors.md) for more on catching and
inspecting conditions with
[`condition-message`](/reference/otium.core/#condition-message).

## Time limits

By default, `ext.http` places no limit on how long a whole request can take. Set
`:timeout` (in seconds) when you want a hard cap on the entire exchange, from
connecting through reading the body. When it expires, the request raises an
`http-error` whose `:reason` is `:timeout`.

```otium
(try
  (http/fetch (str base "/slow") {:timeout 0.1})
  (catch (http/error? problem)
    (problem :reason)))
; => :timeout
```

`ext.http` also has `:idle-timeout`, which limits how long the client waits in
silence for the next bytes to arrive. It defaults to 300 seconds, and `#f`
disables it. The two options serve different jobs: `:timeout` bounds the total
wall-clock time of the request even while data keeps arriving, whereas
`:idle-timeout` resets every time more data comes in, so a long stream stays
open as long as the server stays active.

## Reading a response as it arrives

`http/fetch` waits for the whole body before returning. When a body is large or
arrives over time, use [`open`](/reference/ext.http/#open) instead. It takes the
same options as `http/fetch` and returns a `Response` as soon as the headers
arrive, with the body exposed as an input port under `:body`.

Always open a streamed response inside [`with`](/reference/otium.core/#with) so
the port and its underlying connection are closed when you leave the block, even
if you stop reading early or an error occurs. See [Files and
I/O](../guide/io.md) for how ports work.

You can read a large text body line by line with
[`read-line`](/reference/otium.core/#read-line) until
[`eof-object?`](/reference/otium.core/#eof-object?) is true.

```otium
(with ((response (http/open (str base "/log"))))
  (let loop ((lines '()))
    (let ((line (read-line (response :body))))
      (if (eof-object? line)
          (reverse lines)
          (loop (cons line lines))))))
; => ("06:00 Eddystone lit" "06:15 Bell Rock foghorn on" "06:30 Eddystone clear")
```

For server-sent events (`text/event-stream`), call
[`read-event`](/reference/ext.http/#read-event) in a loop. Each call returns a
table with `:event` (`"message"` unless the server names one), `:data`, and
`:id` if the server sent one, or `nil` when the stream ends.

```otium
(with ((response (http/open (str base "/events") {:idle-timeout 30})))
  (let loop ((events '()))
    (let ((event (http/read-event response)))
      (if (nil? event)
          (reverse events)
          (loop (cons [(event :event) (event :data)] events))))))
; => (["lamp" "Eddystone: main lamp out"] ["lamp" "Eddystone: spare lamp lit"])
```

## Several requests at once

Waiting for a server parks only the thread that is waiting, so other Otium
threads keep running. To run several requests concurrently, start a thread for
each one with [`spawn`](/reference/otium.thread/#spawn) from
[otium.thread](/reference/otium.thread/) and collect the results with
[`join`](/reference/otium.thread/#join).

```otium
(require otium.thread :as thread)

(let ((names ["eddystone" "bell-rock" "fastnet"])
      (threads (map (fn (name)
                      (thread/spawn (fn ()
                                      (http/json (http/fetch (str base "/lights/" name))))))
                    names)))
  (map (fn (t) ((thread/join t) "state")) threads))
; => ["lit" "lit" "fog"]
```

See [Concurrency](../guide/concurrency.md) for more on working with threads,
timeouts, and cancellation.

## What `ext.http` leaves out

`ext.http` speaks HTTP/1.1 without compression, proxies, or cookies. It only
makes requests; there is no HTTP server in the library. For talking to language
model APIs over HTTP, see [Language models](llm.md).

<!-- generated from http.md.spec sha256:41d9ff33337057591229f56fe7e66fd29e479d732fe8f1d9ff4285796475d8a7 -->
