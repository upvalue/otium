# ✨ Command-line programs

With [otium.cli](/reference/otium.cli/), a command-line program describes its arguments, options, and
subcommands as ordinary Lisp data. You pass that description to `cli/compile`
once, then hand the result and a `main` function to `cli/run`. The library reads
the command line, converts and checks the values, prints help text, and reports
mistakes with consistent exit codes.

The examples below build `water`, a program that keeps track of when houseplants
were watered. It starts by printing a schedule for one plant and grows to handle
subcommands.

## The smallest program

Start by requiring `otium.cli` under the alias `cli`. A command description is a
quoted list starting with `command` and the program name, followed by a
`summary` and any arguments it takes:

```otium
(require otium.cli :as cli)

(def water-cli
  (cli/compile
    '(command water
              (summary "Keep track of when houseplants were watered.")
              (argument plant (help "Name of the plant")))))

(def (main args)
  (println (str "Water " (cli/ref args 'plant) " every 7 days."))
  0)

(cli/run water-cli main)
```

`cli/compile` validates the description when the file loads, so typos in
attribute names or duplicate option flags fail immediately. `cli/run` parses the
program's command-line arguments and calls `main` with the parsed values. Inside
`main`, `(cli/ref args 'plant)` looks up the value for `plant` by its symbol
name.

Whatever integer `main` returns becomes the process exit status, so end `main`
with `0` on success.

Save the file as `water.ot` and pass arguments to it after `--`, which separates
`otium`'s own flags from your program's arguments:

```text
$ ./otium water.ot -- fern
Water fern every 7 days.
```

## Help and error messages

Without adding any extra code, `water` supports `-h` and `--help` and exits with
status `0`:

```text
$ ./otium water.ot -- --help
Keep track of when houseplants were watered.

Usage: water [OPTIONS] plant

Arguments and options:
  plant
      Name of the plant
  -h, --help
      Show help
```

If the user makes a mistake, such as leaving out the required `plant` argument,
`cli/run` prints an error to standard error and exits with status `2`:

```text
$ ./otium water.ot --
error: plant: required argument is missing
Try 'water --help' for more information.
```

Adding `(version "0.1.0")` inside the `command` form also enables `--version`.

## Options, flags, and counters

Positional `argument` forms are matched in order. Named arguments come in three
kinds:

- `option` takes a value, written as `-r kitchen`, `--room kitchen`, or
  `--room=kitchen`. Use `(metavar "ROOM")` to name the placeholder in `--help`.
- `flag` is on or off. Passing its name gives `#t`. Add `(negative "--no-mist")`
  to allow turning it off explicitly.
- `counter` counts how many times it appears. Short flags and counters can be
  grouped, so `-vv` gives `2`.

Every option, flag, and counter needs a `names` attribute listing its short
(`-r`) and long (`--room`) spellings.

```otium
(require otium.cli :as cli)

(def water-cli
  (cli/compile
    '(command water
              (summary "Keep track of when houseplants were watered.")
              (argument plant (help "Name of the plant"))
              (option room
                      (names "-r" "--room")
                      (default "living room")
                      (metavar "ROOM")
                      (help "Room where the plant lives"))
              (option note
                      (names "-n" "--note")
                      (metavar "TEXT")
                      (help "Care note"))
              (flag mist
                    (names "-m" "--mist")
                    (negative "--no-mist")
                    (help "Mist the leaves"))
              (counter verbose
                       (names "-v" "--verbose")
                       (help "Show more detail")))))

(def (main args)
  (println (str "plant=" (cli/ref args 'plant)
                " room=" (cli/ref args 'room)
                " note=" (cli/ref args 'note)
                " mist=" (cli/ref args 'mist)
                " verbose=" (cli/ref args 'verbose)))
  0)

(cli/run water-cli main)
```

When the user omits an option or flag that has no `default`, `cli/ref` returns
`#f`. An omitted counter gives `0`.

```text
$ ./otium water.ot -- fern
plant=fern room=living room note=#f mist=#f verbose=0

$ ./otium water.ot -- -vv --mist -r kitchen fern
plant=fern room=kitchen note=#f mist=#t verbose=2
```

## Checking values

By default, arguments and options produce strings. Add a `type` attribute to
convert and check values as they are parsed:

- `(type integer)` accepts whole numbers.
- `(type number)` accepts integers or decimals and returns a floating-point
  number.
- `(range low high)` restricts numeric values to the inclusive interval
  `[low, high]`.
- `(choices "low" "medium" "bright")` restricts a value to one of the listed
  items.

Because the command description is quoted with `'`, nothing inside it is
evaluated. To splice in a computed default or a converter function of your own,
quote the description with backquote (`` ` ``) and mark the evaluated parts with
a comma (`,`):

```otium
(require otium.cli :as cli)

(def default-days 7)

(def (parse-date text)
  (unless (and (= (string-length text) 10)
               (equal? (substring text 4 5) "-")
               (equal? (substring text 7 8) "-"))
    (error (str "expected YYYY-MM-DD, got " text)))
  text)

(def water-cli
  (cli/compile
    `(command water
              (summary "Keep track of when houseplants were watered.")
              (argument plant (help "Name of the plant"))
              (option every
                      (names "-e" "--every")
                      (type integer)
                      (range 1 90)
                      (default ,default-days)
                      (metavar "DAYS")
                      (help "Days between waterings"))
              (option liters
                      (names "-l" "--liters")
                      (type number)
                      (range 0.1 10)
                      (default 0.5)
                      (metavar "L")
                      (help "Amount of water in liters"))
              (option light
                      (names "--light")
                      (choices "low" "medium" "bright")
                      (default "medium")
                      (metavar "LEVEL")
                      (help "Light level"))
              (option since
                      (names "--since")
                      (type ,parse-date)
                      (metavar "YYYY-MM-DD")
                      (help "Last watered date")))))
```

Built-in checks (`integer`, `number`, `range`, and `choices`) produce standard
CLI errors and exit with status `2`:

```text
$ ./otium water.ot -- --every 0 fern
error: every: value outside allowed range; got "0"
Try 'water --help' for more information.

$ ./otium water.ot -- --light dark fern
error: light: value is not an allowed choice; got "dark"
Try 'water --help' for more information.
```

A custom `type` function receives the raw string and returns the converted
value. If that function calls `error`, `cli/parse` does not catch it as a
command-line input error. Instead, the error escapes with a stack trace and exit
status `1`:

```text
$ ./otium water.ot -- --since not-a-date fern
error: expected YYYY-MM-DD, got not-a-date
   --> .../lib/otium/cli.ot:283:5
    |
283 |     (try
    |     ^^^^
...
```

If you want invalid custom input to print a short message and exit with status
`2`, return the value (or `#f`) from the converter and check it in `main`, or
pair the converter with `range` or `choices`, which `otium.cli` checks after
calling your function.

## Repeatable arguments and required options

By default, passing the same option twice is an error, and options are optional.
Two attributes change those rules:

- `(repeat append)` collects every value into a list, in the order given. On a
  positional `argument`, it must be the last positional argument and collects
  all remaining tokens. On an `option`, it allows flags like
  `-n "checked soil" -n "trimmed"`. When omitted, a repeatable option gives
  `'()`.
- `(required #t)` makes an `option` mandatory. Leaving it out fails with exit
  status `2`.

## Subcommands

Nested `command` forms define subcommands. Once a command has subcommands, put
positional arguments on the subcommands rather than on the parent command, and
choose a subcommand on the command line.

Inside `main`, `(cli/ref args 'command-path)` returns the matched command path
as a list of strings, such as `'("water" "schedule")` or `'("water" "log")`.
Match on it to dispatch to the right handler.

Options defined on the parent command are normally accepted only before the
subcommand name. Adding `(global #t)` makes an option, flag, or counter work
both before and after the subcommand, so both `water -v log ...` and
`water log -v ...` set `verbose` to `1`.

Here is the finished `water.ot` program. Save it as `water.ot` to run it:

```otium
(require otium.cli :as cli)

(def default-days 7)

(def (parse-date text)
  (unless (and (= (string-length text) 10)
               (equal? (substring text 4 5) "-")
               (equal? (substring text 7 8) "-"))
    (error (str "expected YYYY-MM-DD, got " text)))
  text)

(def water-cli
  (cli/compile
    `(command water
              (summary "Keep track of when houseplants were watered.")
              (version "0.1.0")
              (counter verbose
                       (names "-v" "--verbose")
                       (global #t)
                       (help "Show more detail"))
              (command schedule
                       (summary "Show a watering schedule.")
                       (argument plants
                                 (repeat append)
                                 (help "Plant names"))
                       (option every
                               (names "-e" "--every")
                               (type integer)
                               (range 1 90)
                               (default ,default-days)
                               (metavar "DAYS")
                               (help "Days between waterings"))
                       (option liters
                               (names "-l" "--liters")
                               (type number)
                               (range 0.1 10)
                               (default 0.5)
                               (metavar "L")
                               (help "Amount of water in liters"))
                       (option light
                               (names "--light")
                               (choices "low" "medium" "bright")
                               (default "medium")
                               (metavar "LEVEL")
                               (help "Light level"))
                       (flag mist
                             (names "-m" "--mist")
                             (negative "--no-mist")
                             (help "Mist the leaves")))
              (command log
                       (summary "Record that plants were watered.")
                       (argument plants
                                 (repeat append)
                                 (help "Plant names"))
                       (option on
                               (names "--on")
                               (type ,parse-date)
                               (required #t)
                               (metavar "YYYY-MM-DD")
                               (help "Date watered"))
                       (option note
                               (names "-n" "--note")
                               (repeat append)
                               (metavar "TEXT")
                               (help "Care note"))))))

(def (run-schedule args)
  (let ((every (cli/ref args 'every))
        (liters (cli/ref args 'liters))
        (light (cli/ref args 'light))
        (mist? (cli/ref args 'mist))
        (verbose (cli/ref args 'verbose)))
    (for-each (fn (plant)
                (println (str plant ": " liters "L every " every " days"
                              (if mist? ", mist leaves" "")))
                (when (> verbose 0)
                  (println (str "  light: " light))))
              (cli/ref args 'plants))
    0))

(def (run-log args)
  (let ((date (cli/ref args 'on))
        (notes (cli/ref args 'note))
        (verbose (cli/ref args 'verbose)))
    (for-each (fn (plant)
                (println (str date " watered " plant))
                (when (> verbose 0)
                  (for-each (fn (note)
                              (println (str "  note: " note)))
                            notes)))
              (cli/ref args 'plants))
    0))

(def (main args)
  (match (cli/ref args 'command-path)
    ((list _ "schedule") (run-schedule args))
    ((list _ "log") (run-log args))))

(cli/run water-cli main)
```

Try both subcommands and the global `-v` flag:

```text
$ ./otium water.ot -- schedule --every 5 --mist fern pothos
fern: 0.5L every 5 days, mist leaves
pothos: 0.5L every 5 days, mist leaves

$ ./otium water.ot -- log -v --on 2025-05-01 -n "checked soil" -n "trimmed" fern pothos
2025-05-01 watered fern
  note: checked soil
  note: trimmed
2025-05-01 watered pothos
  note: checked soil
  note: trimmed

$ ./otium water.ot -- log fern
error: on: required argument is missing
Try 'water log --help' for more information.
```

## Testing a command-line interface

`cli/run` calls `exit`, which makes it awkward to test directly. Use `cli/parse`
in tests instead: it takes the compiled command and a list of argument strings,
and returns an outcome value without exiting.

Inspect the outcome with `cli/outcome-kind` (`'ok`, `'help`, `'version`, or
`'error`), `cli/outcome-values`, and `cli/outcome-diagnostic`:

```otium
(require otium.cli :as cli)
(require otium.test :refer (check report))

;; Assuming `water-cli` from water.ot is in scope:
(let ((ok (cli/parse water-cli '("log" "-v" "--on" "2025-05-01" "fern" "pothos"))))
  (check "log parses" 'ok (cli/outcome-kind ok))
  (let ((vals (cli/outcome-values ok)))
    (check "subcommand path" '("water" "log") (cli/ref vals 'command-path))
    (check "plants list" '("fern" "pothos") (cli/ref vals 'plants))
    (check "global verbose" 1 (cli/ref vals 'verbose))
    (check "missing notes default to empty list" '() (cli/ref vals 'note))))

(let ((bad (cli/parse water-cli '("log" "fern"))))
  (check "missing --on fails" 'error (cli/outcome-kind bad))
  (check "reports on" 'on (cli/ref (cli/outcome-diagnostic bad) 'argument)))

(report "water-cli")
;; => water-cli: 7 checks passed
```

See [Testing](../guide/testing.md) for how to organize and run test files. For
another small program built with `otium.cli`, read `examples/greet.ot`. To
launch external programs from Otium, see [Running other programs](commands.md).

<!-- generated from cli.md.spec sha256:f3b5caf04d650f1ad13397b9ff6ef1df6da7a640ee1b018179a8e4808dc32233 -->
