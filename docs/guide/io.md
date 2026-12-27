# ✨ Files and I/O

A program reads and writes text in several places: files on disk, the terminal,
and strings in memory. If each of those had its own set of functions, you would
have to write separate versions of the same formatting or parsing code for each
one.

Otium solves this with ports. A port is a stream you can read from or write to
through one shared interface. A function that takes an input or output port
works on a file, the terminal, or a string without knowing which it received.
That makes it easy to pass a port around, process a large file one piece at a
time instead of loading it all into memory, and test I/O code against a string
instead of creating temporary files.

The examples below build up a small log for a boat, with one line for each day
at sea. They run in order, so each file read by an example is written by an
earlier one.

## Reading and writing a whole file

When a file is small, you do not need to manage a port yourself.
[`write-file`](/reference/otium.core/#write-file) writes a string to a path,
replacing whatever was there, and
[`read-file`](/reference/otium.core/#read-file) reads the whole file back as a
UTF-8 string.

```otium
(def log-path "voyage.log")

(write-file log-path
            "Day 1: Left harbor under a light west wind.\nDay 2: Crossed the sound, 24 miles.\n")

(read-file log-path)
;; => "Day 1: Left harbor under a light west wind.\nDay 2: Crossed the sound, 24 miles.\n"
```

## Reading a file line by line

For larger files, or when you want to process input as it arrives, open a port
with [`open-input-file`](/reference/otium.core/#open-input-file) inside
[`with`](/reference/otium.core/#with). `with` closes the port when its body
finishes, even if an error is raised partway through.

[`read-line`](/reference/otium.core/#read-line) reads one line at a time without
its trailing newline. When no input remains, it returns a distinct end-of-file
object. Test for it with [`eof-object?`](/reference/otium.core/#eof-object?).
The end-of-file object is not `nil` and is truthy in Otium, so a plain
truthiness check will not stop the loop.

```otium
(def (read-entries port)
  (let ((entries []))
    (let loop ()
      (let ((line (read-line port)))
        (unless (eof-object? line)
          (push! entries line)
          (loop))))
    entries))

(with ((port (open-input-file log-path)))
  (read-entries port))
;; => ["Day 1: Left harbor under a light west wind." "Day 2: Crossed the sound, 24 miles."]
```

Because `read-entries` takes a port rather than a file path, the same function
will work on string ports later in this guide.

## Writing and appending through a port

[`open-output-file`](/reference/otium.core/#open-output-file) opens a file for
writing. By default it replaces the file if it already exists, discarding its
previous contents. To add to the end of an existing file instead, pass
`{:if-exists :append}` as the second argument.

[`write-string`](/reference/otium.core/#write-string) writes raw text to a port.

```otium
(with ((port (open-output-file log-path {:if-exists :append})))
  (write-string "Day 3: Anchored in Seal Cove before rain.\n" port))

(with ((port (open-input-file log-path)))
  (length (read-entries port)))
;; => 3
```

## Printing for people and for code

Otium provides three main printing functions:

- [`display`](/reference/otium.core/#display) prints values in a form meant for
  people: strings appear without quotes, and multiple arguments are separated by
  spaces.
- [`println`](/reference/otium.core/#println) works like `display` and adds a
  newline at the end.
- [`write`](/reference/otium.core/#write) prints values in a form that
  [`read`](/reference/otium.core/#read) can parse back as Otium data, keeping
  quotes and escapes on strings.

Unlike Scheme, `display` and `write` do not take a port argument. They always
write to [`current-output-port`](/reference/otium.core/#current-output-port),
because every argument you pass is a value to print.

```otium
(display "Day 4:" "Calm morning") ; prints: Day 4: Calm morning
(println "Day 4:" "Calm morning") ; prints: Day 4: Calm morning (followed by a newline)
(write "Day 4: Calm morning")     ; prints: "Day 4: Calm morning"
```

When you want to print to a specific port, use
[`display-to`](/reference/otium.core/#display-to) or
[`write-to`](/reference/otium.core/#write-to), which take the port first.

```otium
(def (write-entry port day note)
  (display-to port (str "Day " day ": " note "\n")))

(with ((port (open-output-file log-path {:if-exists :append})))
  (write-entry port 4 "Calm morning; dried the sails."))

(last (with ((port (open-input-file log-path)))
        (read-entries port)))
;; => "Day 4: Calm morning; dried the sails."
```

Here is `write-to` paired with `read` to save a structured entry and read it
back as a list:

```otium
(def datum-path "entry.ot")

(with ((port (open-output-file datum-path)))
  (write-to port '("Day 4" "Calm morning; dried the sails.")))

(with ((port (open-input-file datum-path)))
  (read port))
;; => ("Day 4" "Calm morning; dried the sails.")
```

## String ports and redirecting output

A string port behaves like a file port in memory.
[`open-input-string`](/reference/otium.core/#open-input-string) turns a string
into an input port, so you can pass it straight to `read-entries`:

```otium
(with ((port (open-input-string "Day 1: Clear skies.\nDay 2: Fog off the point.\n")))
  (read-entries port))
;; => ["Day 1: Clear skies." "Day 2: Fog off the point."]
```

[`open-output-string`](/reference/otium.core/#open-output-string) creates an
output port that collects written text, and
[`get-output-string`](/reference/otium.core/#get-output-string) returns the
string built so far:

```otium
(with ((port (open-output-string)))
  (write-entry port 1 "Clear skies.")
  (get-output-string port))
;; => "Day 1: Clear skies.\n"
```

Functions that call `println` or `display` write to `current-output-port`.
Because `current-output-port` is a dynamic param, a caller can redirect that
output with [`with-params`](/reference/otium.core/#with-params) without changing
the function itself.
[`with-output-to-string`](/reference/otium.core/#with-output-to-string) wraps
that pattern to capture everything a zero-argument function prints:

```otium
(def (print-summary entries)
  (println "Logged" (length entries) "days."))

(with-output-to-string
  (fn () (print-summary ["Day 1: Clear skies." "Day 2: Fog off the point."])))
;; => "Logged 2 days.\n"
```

See [Dynamic params](params.md) for how params scope across calls, and
[Testing](testing.md) for writing checks against functions that read or print.

## Paths and directories

Joining path segments by hand with `"/"` is fragile when a segment already ends
in a separator or when code runs on Windows.
[otium.path](/reference/otium.path/) works on path strings without touching the
disk, and [otium.file](/reference/otium.file/) adds directory and file helpers
on top of what `otium.core` provides.

Use [`path/join`](/reference/otium.path/#join) to assemble paths,
[`file/make-directories`](/reference/otium.file/#make-directories) to create a
directory along with any missing parent directories,
[`file-exists?`](/reference/otium.core/#file-exists?) to check whether a path
exists, and [`list-directory`](/reference/otium.core/#list-directory) to get the
entry names inside a directory.

```otium
(require otium.path :as path)
(require otium.file :as file)

(def log-dir (path/join "logs" "2026"))
(file/make-directories log-dir)

(def may-log (path/join log-dir "may.log"))
(def june-log (path/join log-dir "june.log"))
(write-file may-log "Day 1: Left harbor.\nDay 2: Crossed the sound.\n")
(write-file june-log "Day 1: Sailed to Pine Island.\n")

(file-exists? may-log)
;; => #t

(sort (list-directory log-dir))
;; => ["june.log" "may.log"]
```

`list-directory` returns names relative to the directory, so join each name back
onto `directory` before opening it:

```otium
(def (count-all-entries directory)
  (for ((name :in (sort (list-directory directory)))
        (total :sum (with ((port (open-input-file (path/join directory name))))
                      (length (read-entries port)))))
    => total))

(count-all-entries log-dir)
;; => 3
```

## Handling missing or unreadable files

When a file cannot be opened, Otium raises a `file-error` condition table. Its
`:path` entry holds the path that failed, along with `:message` and `:reason`.
Catch it with [`try`](/reference/otium.core/#try) and
[`type-pred`](/reference/otium.core/#type-pred):

```otium
(def (read-log-or-empty file)
  (try
    (with ((port (open-input-file file)))
      (read-entries port))
    (catch ((type-pred 'file-error) problem)
      (str "Missing log: " (problem :path)))))

(read-log-or-empty (path/join log-dir "july.log"))
;; => "Missing log: logs/2026/july.log"
```

See [Errors and recovery](errors.md) for more on conditions, catching specific
types, and cleanup.

## JSON

[otium.json](/reference/otium.json/) converts between Otium values and JSON text
with [`json/encode`](/reference/otium.json/#encode) and
[`json/parse`](/reference/otium.json/#parse). Table keys must be strings, and
JSON `null` parses as [`json/null`](/reference/otium.json/#null), not `nil`
(putting `nil` into an Otium table deletes the key, so a separate sentinel keeps
`null` fields intact).

```otium
(require otium.json :as json)

(def boat {"name" "Kestrel" "length-ft" 26 "next-port" json/null})
(def boat-path "kestrel.json")
(write-file boat-path (json/encode boat))

(def loaded (json/parse (read-file boat-path)))
(loaded "name")
;; => "Kestrel"

(eq? (loaded "next-port") json/null)
;; => #t

(nil? (loaded "next-port"))
;; => #f
```

## Running another program

[otium.command](/reference/otium.command/) runs external programs directly from
an array of arguments without passing through a shell.
[`command/output`](/reference/otium.command/#output) runs a command, returns its
standard output with trailing line breaks removed, and raises an error if the
command exits with a non-zero status.

```otium
(require otium.command :as command)

(command/output ["head" "-n" "1" log-path])
;; => "Day 1: Left harbor under a light west wind."
```

## Binary data

Ports also support raw bytes through
[`open-binary-input-file`](/reference/otium.core/#open-binary-input-file),
[`open-binary-output-file`](/reference/otium.core/#open-binary-output-file),
[`open-input-bytevector`](/reference/otium.core/#open-input-bytevector),
[`open-output-bytevector`](/reference/otium.core/#open-output-bytevector),
[`read-bytevector`](/reference/otium.core/#read-bytevector), and
[`write-bytevector`](/reference/otium.core/#write-bytevector). See the
[otium.core](/reference/otium.core/) reference for the full set of port and
bytevector functions.

<!-- generated from io.md.spec sha256:7ef66e863cfb9b67054ec50b0e6f4dd46b3a18f784bd018d6f8d22ce2dbfd7f5 -->
