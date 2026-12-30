# ✨ Running other programs

Sometimes the quickest way to do a job is to call a tool that is already on the
machine, such as `sort`, `wc`, or a media utility. The
[otium.command](/reference/otium.command/) namespace starts external programs
and waits for them to finish.

It centres on two functions:

- [`output`](/reference/otium.command/#output) runs a program and returns what
  it printed as a string. Use it when you want the result and any failure should
  raise an error.
- [`run`](/reference/otium.command/#run) streams output as it arrives and
  returns a table telling you how the program ended. Use it when you want to
  watch a long job or decide for yourself what its exit status means.

A program started through `otium.command` gets no standard input and no
terminal. It is meant for non-interactive tools, not for opening an editor or
answering prompts; a program that tries to read from the user gets end-of-file
or fails instead of hanging.

If you are looking for how to read arguments passed to your own Otium program,
see [Command-line programs](cli.md).

## Getting what a program prints

Require `otium.command` and pass an array with the program name and its
arguments to `output`. A name without `/` is looked up in `PATH`.

```otium
(require otium.command :as command)

(command/output ["uname" "-s"])
; => "Linux" (or "Darwin" on macOS)
```

`output` strips trailing line breaks from the end of the text, while keeping
line breaks inside it.

Suppose a band is putting its recording notes in order in a temporary directory.
We can write a tracklist file, sort it with `sort`, and split the returned
string into an array of lines with
[`string-split`](/reference/otium.core/#string-split):

```otium
(require otium.file :as file)
(require otium.path :as path)

(def studio (path/join (file/temporary-directory) "band-recordings"))
(file/make-directories studio)

(def tracklist (path/join studio "tracklist.txt"))
(write-file tracklist "03 - Midnight Train\n01 - Warmup\n02 - Harbor Lights\n")

(def sorted (command/output ["sort" tracklist]))
; => "01 - Warmup\n02 - Harbor Lights\n03 - Midnight Train"

(string-split sorted "\n")
; => ["01 - Warmup" "02 - Harbor Lights" "03 - Midnight Train"]
```

## Commands are arrays, not shell strings

No shell reads the command array. Each element is passed straight to the
operating system as one argument, so file names with spaces, apostrophes, or
parentheses need no quoting:

```otium
(def live-notes (path/join studio "04 - Don't Stop (Live).txt"))
(write-file live-notes "take 1: too fast\ntake 2: keeper\n")

(string-trim (command/output ["wc" "-l" live-notes]))
; => "2 /tmp/band-recordings/04 - Don't Stop (Live).txt"
```

Because no shell is involved, characters that a shell would interpret mean
nothing special. Wildcards, pipes, and environment variables arrive as plain
text:

```otium
(command/output ["echo" "*.txt" "$HOME" "|"])
; => "*.txt $HOME |"
```

When you actually want shell features such as globbing or a pipeline, run `sh`
with `-c` explicitly. Do not splice untrusted or external text into that shell
string, because the shell will parse spaces, quotes, and command separators in
it and can end up running unintended commands. Pass dynamic values as extra
arguments after the command name (`"sh"` below, which becomes `$0`) and refer to
them as `"$1"`, `"$2"`, and so on:

```otium
(string-trim (command/output ["sh" "-c" "ls \"$1\"/*.txt | wc -l" "sh" studio]))
; => "2"
```

## When a command fails

`output` expects an exit status of `0`. If the program exits with any other
status, is stopped by a signal, or hits a time limit, `output` raises a
`command-error` condition. Catch it with
[`command/failed?`](/reference/otium.command/#failed?).

The condition table holds the exit status under `:exit` (or `:signal` or
`:timeout`), what the program printed to standard output under `:output`, and
its trimmed standard error under `:errors`:

```otium
(try
  (command/output ["wc" "-l" (path/join studio "missing.txt")])
  (catch (command/failed? err)
    [(err :exit) (err :errors)]))
; => [1 "wc: /tmp/band-recordings/missing.txt: No such file or directory"]
```

Trying to start a program that does not exist also raises `command-error`, in
both `output` and `run`. Use
[`condition-message`](/reference/otium.core/#condition-message) when you only
need a readable summary:

```otium
(try
  (command/run ["no-such-audio-tool"])
  (catch (command/failed? err)
    (condition-message err)))
; => "no-such-audio-tool: there is no such program"
```

See [Errors and recovery](../guide/errors.md) for more on catching and
inspecting conditions.

## Streaming output and inspecting results with `run`

Unlike `output`, `run` does not raise when a program exits with a non-zero
status, ends on a signal, or times out. It takes an optional table of options
and calls `:on-output` with each chunk of text as it arrives.

By default, standard error goes to `:on-output` along with standard output. Pass
`:on-errors` as well to keep error messages separate:

```otium
(def warnings (buffer))

(def check-result
  (command/run ["sh" "-c" "echo 'take 1: ok'; echo 'take 2: clipped' >&2; exit 2"]
               {:on-output (fn (text) (display text))
                :on-errors (fn (text) (buffer-push! warnings text))}))
; prints: take 1: ok
; => {:exit 2}

(string-trim (buffer->string warnings))
; => "take 2: clipped"
```

`run` returns one of three tables: `{:exit status}` when the program exited
normally, `{:signal number}` when a signal ended it, or `{:timeout seconds}`
when its time limit ran out. You can handle all three with
[`match`](/reference/otium.core/#match):

```otium
(def (describe-result result)
  (match result
    ({:exit 0} "ok")
    ({:exit code} (str "failed with status " code))
    ({:signal sig} (str "stopped by signal " sig))
    ({:timeout secs} (str "timed out after " secs "s"))))

(describe-result check-result)
; => "failed with status 2"

(describe-result (command/run ["sh" "-c" "kill -9 $$"]))
; => "stopped by signal 9"
```

See [Pattern matching](../guide/matching.md) for the full table and pattern
syntax.

## Time limits and working directory

Both `run` and `output` accept `:directory` and `:timeout` in their options
table.

`:directory` sets the working directory for that command without changing your
own program's current directory:

```otium
(string-split (command/output ["ls"] {:directory studio}) "\n")
; => ["04 - Don't Stop (Live).txt" "tracklist.txt"]
```

`:timeout` sets the maximum number of seconds the program may run. If it is
still running when the limit passes, Otium asks it to terminate and then kills
it along with anything it started. Output printed before the timeout is still
delivered to `:on-output`:

```otium
(def slow-out (buffer))

(command/run ["sh" "-c" "echo 'checking takes...'; sleep 5"]
             {:timeout 0.2
              :on-output (fn (text) (buffer-push! slow-out text))})
; => {:timeout 0.2}

(string-trim (buffer->string slow-out))
; => "checking takes..."
```

With `output`, a timeout raises a `command-error` whose `:timeout` field holds
the limit.

## Running several programs at once

Waiting for a command parks only the thread that called `run` or `output`. Other
threads in [otium.thread](/reference/otium.thread/) keep running, so you can
start several commands at once with
[`thread/spawn`](/reference/otium.thread/#spawn) and collect their results with
[`thread/join`](/reference/otium.thread/#join):

```otium
(require otium.thread :as thread)

(def t1 (thread/spawn (fn () (command/output ["wc" "-l" tracklist]))))
(def t2 (thread/spawn (fn () (command/output ["wc" "-l" live-notes]))))

[(string-trim (thread/join t1)) (string-trim (thread/join t2))]
; => ["3 /tmp/band-recordings/tracklist.txt" "2 /tmp/band-recordings/04 - Don't Stop (Live).txt"]
```

If you stop a waiting thread with
[`thread/kill!`](/reference/otium.thread/#kill!), Otium also stops the external
program it was waiting on:

```otium
(def sleeper (thread/spawn (fn () (command/run ["sleep" "30"]))))
(thread/sleep 0.05)
(thread/kill! sleeper :cancelled)
(thread/join sleeper)
; => :cancelled
```

See [Concurrency](../guide/concurrency.md) for more on threads, groups, and
cancellation, and [otium.command](/reference/otium.command/) for the remaining
options and helpers.

<!-- generated from commands.md.spec sha256:f417e2379d72d2f24ca24959ca839b2aa7132ffb453f7d6e802065f1890cece7 -->
