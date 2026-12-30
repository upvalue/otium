# ✨ Libraries

Every Otium program starts with [otium.core](/reference/otium.core/) already in
scope: numbers, strings, collections, control flow, macros, conditions, and
basic file and port I/O. Everything else is a library that you load with
`require`.

Pass `:as` to give a library a short alias for qualified calls:

```otium
(require otium.date :as date)

(date/text (date/add (date/of 2026 3 15) {:days 10}))
;; => "2026-03-25"
```

See [Namespaces](../guide/namespaces.md) for `:refer`, grouped requires, and how
load paths work.

## `otium.*` and `ext.*`

Both library prefixes are always on the load path.

Libraries under `otium.*` work with nothing else installed beyond Otium and the
operating system. Libraries under `ext.*` may need external C libraries on the
machine. Modules in `ext.*` may require `otium.*`, never the reverse.

The `ext.*` libraries on this page need:

- `ext.http` and `ext.llm` (which builds on `ext.http`): Mbed TLS.
- `ext.sqlite`: SQLite.
- `ext.ui.window`: SDL3, HarfBuzz and FreeType.

## Libraries by job

### Data, dates and helpers

- [otium.extra](/reference/otium.extra/): threading macros (`->`, `->>`),
  `partial`, `comp`, `group-by` and `frequencies`.
- [otium.bytes](/reference/otium.bytes/): reading and writing little-endian
  unsigned integers in bytevectors.
- [otium.resource](/reference/otium.resource/): wrapping values with a `close`
  method so `with` cleans them up.
- [otium.date](dates.md): calendar dates, times of day, instants and time zones.
- [otium.random](uuids.md): random integers, choices and bytes from the
  operating system.
- [otium.uuid](uuids.md): v7 and v4 UUIDs, plus tagged TypeIDs.
- `otium.time`: monotonic clock in seconds for measuring elapsed time.
- [ext.sqlite](sqlite.md): SQLite databases and composable SQL queries.

### Programs and the operating system

- [otium.cli](cli.md): parsing command-line arguments, options, flags and
  subcommands.
- [otium.command](commands.md): running other programs and capturing or
  streaming their output.
- `otium.process`: raw command-line arguments, environment variables, OS and CPU
  names, process ID and interrupt handlers.

### Networking and services

- [otium.socket](sockets.md): Unix and TCP stream sockets that park only the
  waiting thread.
- [otium.ninep.server](ninep.md) and [otium.ninep.client](ninep.md): serving and
  reading virtual files over 9P2000.
- [ext.http](http.md): HTTP and HTTPS requests, streamed responses and
  server-sent events.
- [ext.llm](llm.md): chat completions and streaming replies from OpenRouter,
  OpenAI and compatible local servers.

### Interfaces

- [otium.ui](ui.md): retained widget trees, layout, focus and keymaps.
- [ext.ui.window](ui.md): desktop windows that render `otium.ui` views.
- [otium.tui](tui.md): full-screen terminal interfaces built from `otium.ui`
  widgets.

## In the language guide

Several libraries are covered in the language guide alongside the core language:

- `otium.thread`: cooperative threads, locks and message-passing actors
  ([Concurrency](../guide/concurrency.md)).
- `otium.test`: checks and test reports ([Testing](../guide/testing.md)).
- `otium.ffi`: calling C functions from shared libraries ([Foreign
  functions](../guide/ffi.md)).
- `otium.json`, `otium.path` and `otium.file`: JSON encoding and decoding, path
  manipulation and filesystem helpers ([Files and I/O](../guide/io.md)).

<!-- generated from overview.md.spec sha256:c0a6d223ec5f392ce6c508296227d2d3da490dac021c8104bb6326fafc07d48b -->
