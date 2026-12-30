# ✨ Serving files over 9P

9P is the file protocol from Plan 9. It lets a program expose its state as a
tree of files and directories over a socket, without writing anything to disk.
When another program or a shell script wants to inspect a running process, files
give it an interface it already knows how to use.

Otium provides [otium.ninep.server](/reference/otium.ninep.server/) to serve a
tree and [otium.ninep.client](/reference/otium.ninep.client/) to read one. Both
speak 9P2000, and both only read files so far: writing, creating, and deleting
files are refused with `"permission denied"`.

## Serving a file

A tree is built from directories and files.
[`ninep/file`](/reference/otium.ninep.server/#file) takes a table with a `:read`
function that returns a string or a bytevector.
[`ninep/dir`](/reference/otium.ninep.server/#dir) takes a table mapping names to
nodes. [`ninep/serve`](/reference/otium.ninep.server/#serve) listens on a socket
address and takes a function that returns the root directory for each connecting
client.

Here is a greenhouse server with one file, `temperature`, listening on the Unix
socket `/tmp/greenhouse.sock`:

```otium
(require otium.ninep.server :as ninep)

(def temperature 21.5)

(def (root)
  (ninep/dir {"temperature" (ninep/file {:read (fn () (str temperature "\n"))})}))

(def server (ninep/serve "unix:/tmp/greenhouse.sock" (fn (_) (root))))
```

The `:read` function runs each time a client opens the file, so every open sees
the current temperature.

`ninep/serve` keeps the function value you pass to it. Wrapping `(root)` in
`(fn (_) (root))` means redefining `root` later takes effect for new connections
without restarting the server. If you pass `root` directly instead, you have to
stop the server and start it again after changing the tree.

## Reading files

From Otium, connect with
[`client/connect`](/reference/otium.ninep.client/#connect) and read a file with
[`client/read-file`](/reference/otium.ninep.client/#read-file). Binding the
client in `with` closes the connection when the block finishes.

```otium
(require otium.ninep.client :as client)

(with ((c (client/connect "unix:/tmp/greenhouse.sock")))
  (client/read-file c "/temperature"))
;; => "21.5\n"

(set! temperature 23.0)

(with ((c (client/connect "unix:/tmp/greenhouse.sock")))
  (client/read-file c "/temperature"))
;; => "23.0\n"
```

Because the server speaks standard 9P2000, other tools can read it too. With
plan9port's `9p` command in a shell:

```sh
9p -a 'unix!/tmp/greenhouse.sock' read temperature
```

Notice that `9p` separates the transport and path with `!`, while Otium uses
`:`.

## Directories

`ninep/dir` accepts either a table, when the names inside are fixed, or a
function that returns a table each time the directory is listed or walked. Use a
function when entries come and go while the server is running.

Here the greenhouse adds a `plants` directory backed by a mutable table of
notes:

```otium
(def notes {"basil" "Keep soil damp.\n"
            "fig" "Prune in late winter.\n"})

(def (plant-files)
  (for ((name text :in notes)
        (files := {} (put! files name (ninep/file {:read (fn () text)}))))
    => files))

(def (root)
  (ninep/dir {"temperature" (ninep/file {:read (fn () (str temperature "\n"))})
              "plants" (ninep/dir plant-files)}))
```

A new connection picks up the redefined `root`. Inside that connection,
[`client/list-directory`](/reference/otium.ninep.client/#list-directory) sees
new entries as soon as `notes` changes:

```otium
(with ((c (client/connect "unix:/tmp/greenhouse.sock")))
  (let ((before (client/list-directory c "/plants")))
    (put! notes "tomato" "Needs full sun.\n")
    [before
     (client/list-directory c "/plants")
     (client/read-file c "/plants/tomato")]))
;; => [["basil" "fig"] ["basil" "fig" "tomato"] "Needs full sun.\n"]
```

## When something goes wrong

Call [`ninep/fail`](/reference/otium.ninep.server/#fail) inside a file or
directory function to refuse a request with a message. Any other error raised
there is also caught and sent back as its message. On the client, the refusal
arrives as a condition of type `'ninep-error`.

Suppose the greenhouse sensor can go offline, setting `temperature` to `nil`:

```otium
(def (read-temperature)
  (if temperature
      (str temperature "\n")
      (ninep/fail "sensor offline")))

(def (root)
  (ninep/dir {"temperature" (ninep/file {:read read-temperature})
              "plants" (ninep/dir plant-files)}))

(set! temperature nil)

(with ((c (client/connect "unix:/tmp/greenhouse.sock")))
  (try
    (client/read-file c "/temperature")
    (catch ((type-pred 'ninep-error) err)
      (condition-message err))))
;; => "sensor offline"
```

Asking for a path that does not exist raises a `'ninep-error` with
`"file not found"`. See [Errors and recovery](../guide/errors.md) for more on
catching and inspecting conditions.

## A file that waits

`ninep/file` computes a file's full contents when a client opens it. That does
not work for a stream that keeps growing, such as a journal of events in the
greenhouse.

For a custom file, define a class that extends
[`ninep/File`](/reference/otium.ninep.server/#File) and implement
[`ninep/open`](/reference/otium.ninep.server/#open) and
[`ninep/read-at`](/reference/otium.ninep.server/#read-at). `ninep/open` returns
a handle for that open file, and `ninep/read-at` receives the handle, the
requested offset, and the maximum byte count. It must return a bytevector of at
most `count` bytes; an empty bytevector signals the end of the file.

Because the server runs each request on its own thread, state shared across
requests needs a lock from [otium.thread](/reference/otium.thread/). Here
`Journal` holds a mutex and a condition variable so readers wait until a new
entry is recorded:

```otium
(require otium.thread :as thread)

(defclass Journal
  :is ninep/File
  (lines :init [])
  (lock :init (thread/mutex))
  (added :init (thread/condvar)))

(defclass JournalReader
  journal
  (next :init 0))

(defmethod (ninep/open (j Journal) access)
  (unless (eq? access :read) (ninep/fail "permission denied"))
  (make JournalReader :journal j))

(defmethod (ninep/read-at (r JournalReader) _offset count)
  (let ((j (r :journal)))
    (thread/with-lock (j :lock)
      (while (= (r :next) (length (j :lines)))
        (thread/condvar-wait (j :added) (j :lock)))
      (let ((bytes (string->utf8 ((j :lines) (r :next)))))
        (set! (r :next) (+ (r :next) 1))
        (if (> (bytevector-length bytes) count)
            (bytevector-copy bytes 0 count)
            bytes)))))

(def (record! j text)
  (thread/with-lock (j :lock)
    (push! (j :lines) (str text "\n")))
  (thread/condvar-broadcast! (j :added)))
```

Add the journal to `root`:

```otium
(def journal (make Journal))

(def (root)
  (ninep/dir {"temperature" (ninep/file {:read read-temperature})
              "plants" (ninep/dir plant-files)
              "journal" journal}))
```

Do not use `client/read-file` on a file that never ends, because it keeps
reading until it receives an empty bytevector. Instead, open the file with
[`client/open`](/reference/otium.ninep.client/#open) and read one chunk at a
time with [`client/read-at`](/reference/otium.ninep.client/#read-at). Wrap a
read in [`thread/with-timeout`](/reference/otium.thread/#with-timeout) when you
do not want to wait indefinitely; if the timeout fires, the client cancels the
waiting request on the server and raises a timeout condition matched by
[`thread/timeout?`](/reference/otium.thread/#timeout?).

```otium
(record! journal "vent opened")

(with ((c (client/connect "unix:/tmp/greenhouse.sock"))
       (f (client/open c "/journal")))
  (thread/spawn (fn ()
                  (thread/sleep 0.02)
                  (record! journal "mister started")))
  (let ((first (utf8->string (client/read-at f 0 256)))
        (second (utf8->string (client/read-at f 0 256)))
        (third (try
                 (thread/with-timeout 0.05
                   (utf8->string (client/read-at f 0 256)))
                 (catch (thread/timeout? _)
                   :nothing-yet))))
    [first second third]))
;; => ["vent opened\n" "mister started\n" :nothing-yet]
```

See [Records and classes](../guide/classes.md) for `defclass` and generic
methods, and [Concurrency](../guide/concurrency.md) for threads, locks, and
timeouts.

## Addresses and access

Both `ninep/serve` and `client/connect` take address strings in the format of
[otium.socket](/reference/otium.socket/): `"unix:/tmp/greenhouse.sock"` for a
Unix domain socket, or `"tcp:127.0.0.1:5640"` for TCP. Passing port `0` asks the
operating system for a free port, which you can inspect with
[`ninep/address`](/reference/otium.ninep.server/#address).

There is no authentication. The `user` argument passed to the server's root
function is only whatever name the client sent, which defaults to its `USER`
environment variable or the `:user` option to `client/connect`. Do not trust it
for access control.

Prefer Unix sockets when the server and its clients live on the same machine,
where filesystem permissions on the socket or its parent directory decide who
can connect. Think carefully before listening on TCP, especially on an address
reachable from other machines, because anyone who can reach the port can read
every file you serve. See [Sockets](sockets.md) for more on addresses and
listeners.

## Keeping a server running and stopping it

`ninep/serve` starts accepting clients on a background thread and returns right
away. In a program whose only job is to serve files, call
[`ninep/wait`](/reference/otium.ninep.server/#wait) at the end so the program
stays alive until the server is stopped:

```otium
(ninep/wait server)
```

To shut a server down from code, call
[`ninep/stop!`](/reference/otium.ninep.server/#stop!). It stops listening,
disconnects active clients, closes any open files, and removes a Unix socket
file. You can also bind a server in `with` so it stops automatically when
leaving the block.

```otium
(ninep/stop! server)
```

See the [otium.ninep.server](/reference/otium.ninep.server/) and
[otium.ninep.client](/reference/otium.ninep.client/) reference pages for the
full set of operations, including custom directories, file metadata, and
byte-level reads.

<!-- generated from ninep.md.spec sha256:cfef04438fb7b8473ba0c3d30fc7bd255daef38e1bb5495d5a0022fc3d463011 -->
