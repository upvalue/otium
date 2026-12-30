# ✨ Testing

A test in Otium is an ordinary program. It loads the namespace you want to test,
runs a series of checks with [otium.test](/reference/otium.test/), and exits
with status 1 at the first check that fails. Because it behaves like any other
command-line program, any shell script or build tool can run it and check its
exit status.

The examples below build and test a small `bus.fares` namespace that calculates
bus fares in cents.

## A namespace and a test file

Put your source files in `src/` and your tests in `test/` (Otium's own tests
live in `tests/`):

```text
src/
  bus/
    fares.ot
test/
  fares_test.ot
```

Start with `src/bus/fares.ot`, which computes a fare from a zone count and an
optional rider category:

```otium
;; src/bus/fares.ot
(ns bus.fares)

(def (fare zones &optional (rider :adult))
  (when (<= zones 0)
    (error {:type 'invalid-zones
            :message "zones must be positive"}))
  (let ((base (+ 160 (* 80 zones))))
    (cond
      ((eq? rider :adult) base)
      ((eq? rider :child) (/ base 2))
      ((eq? rider :senior) (- base 80))
      (else (error {:type 'unknown-rider
                    :message (str "unknown rider: " rider)})))))
```

In `test/fares_test.ot`, require `bus.fares` and `otium.test`, run a few checks,
and print a summary at the end:

```otium
;; test/fares_test.ot
(require bus.fares :as fares)
(require otium.test :refer (check report))

(check "single zone adult" 240 (fares/fare 1))
(check "two zones adult" 320 (fares/fare 2))
(check "two zones child" 160 (fares/fare 2 :child))
(check "three zones senior" 320 (fares/fare 3 :senior))

(report "bus.fares")
```

Run the test file with `-L src` so Otium can find `bus.fares`:

```sh
./otium -L src test/fares_test.ot
```

```text
bus.fares: 4 checks passed
```

If your project has a `project.ot` file with `(paths "src")`, you can drop
`-L src` and run `./otium test/fares_test.ot` directly. See
[Namespaces](namespaces.md) for how load paths work.

## Checks and reports

[`check`](/reference/otium.test/#check) takes a label, the expected value, and
the actual value:

```otium
(check "two zones child" 160 (fares/fare 2 :child))
```

The expected value comes before the actual value. The label is optional
(`(check expected actual)` also works), though labeling each check makes it much
easier to tell which case failed.

[`report`](/reference/otium.test/#report) prints the name you give it along with
the count of checks that passed. Put it at the end of the file so it only prints
when every check succeeds.

## Reading a failure

Suppose a check expects the wrong fare for a child ticket:

```otium
(check "single zone adult" 240 (fares/fare 1))
(check "two zones child" 150 (fares/fare 2 :child))
(check "three zones senior" 320 (fares/fare 3 :senior))

(report "bus.fares")
```

Running the file prints the failing check and exits with status 1:

```text
FAIL two zones child
  expected: 150
  actual:   160
```

The first line names the failing label. The next two lines print the expected
and actual values in readable form, as written by `write`. The program stops at
that check, so `"three zones senior"` and `report` do not run.

## Testing errors

To verify that an expression raises a condition, use
[`fails?`](/reference/otium.test/#fails?). Pass it a zero-argument function that
runs the code you expect to fail:

```otium
(require otium.test :refer (check fails? report))

(check "zero zones fails" #t (fails? (fn () (fares/fare 0))))
(check "negative zones fails" #t (fails? (fn () (fares/fare -1))))
```

`fails?` returns `#t` if calling the function raises any condition, and `#f` if
it returns normally.

Because `fails?` catches any condition, a typo or an unrelated bug can make it
pass for the wrong reason. When you want to check which error was raised, catch
it with [`try`](/reference/otium.core/#try) and inspect the condition with
[`error?`](/reference/otium.core/#error?) and
[`condition-type`](/reference/otium.core/#condition-type):

```otium
(check "invalid-zones error type"
       'invalid-zones
       (try
         (fares/fare 0)
         (catch (error? problem)
           (condition-type problem))))
```

If `(fares/fare 0)` returns a number instead of raising an error, the check
fails because the number does not match `'invalid-zones`. See [Errors and
recovery](errors.md) for more on conditions and `try`.

## What `check` compares

`check` compares expected and actual values with
[`equal?`](/reference/otium.core/#equal?). Numbers, strings, booleans, symbols,
keywords, lists, and arrays compare by their contents.

Tables, records, and class instances are only `equal?` to themselves. Two
separate tables with the same keys and values are not `equal?`. Suppose
`bus.fares` adds a `ticket` function that returns a table:

```otium
;; in src/bus/fares.ot
(def (ticket zones &optional (rider :adult))
  {:zones zones
   :rider rider
   :cents (fare zones rider)})
```

Comparing two calls to `fares/ticket` directly with `equal?` returns `#f`:

```otium
(equal? (fares/ticket 2 :child)
        (fares/ticket 2 :child))
;; => #f
```

Check a table, record, or class instance by reading its fields:

```otium
(let ((t (fares/ticket 2 :child)))
  (check "ticket zones" 2 (t :zones))
  (check "ticket rider" :child (t :rider))
  (check "ticket cents" 160 (t :cents)))
```

See [Values and types](values.md) for the full equality rules.

## Testing code that prints or reads

Functions that write to output or read from input can be tested in memory using
string ports, without touching the terminal or creating temporary files.

Suppose `bus.fares` adds `print-receipt`, which prints to the current output
port, and `read-total`, which reads one zone count per line from an input port
and sums the fares:

```otium
;; in src/bus/fares.ot
(def (print-receipt t)
  (println (str "Zones: " (t :zones)))
  (println (str "Total: " (t :cents) " cents")))

(def (read-total port)
  (let loop ((line (read-line port))
             (total 0))
    (if (eof-object? line)
        total
        (loop (read-line port)
              (+ total (fare (string->number line)))))))
```

To test `print-receipt`, wrap the call in
[`with-output-to-string`](/reference/otium.core/#with-output-to-string), which
captures everything written to the current output port and returns it as a
string:

```otium
(let ((t (fares/ticket 2 :child)))
  (check "receipt output"
         "Zones: 2\nTotal: 160 cents\n"
         (with-output-to-string
           (fn () (fares/print-receipt t)))))
```

To test `read-total`, turn a string into an input port with
[`open-input-string`](/reference/otium.core/#open-input-string) inside
[`with`](/reference/otium.core/#with) and pass that port in:

```otium
(check "total from input port"
       560
       (with ((in (open-input-string "1\n2\n")))
         (fares/read-total in)))
```

If a function reads from
[`current-input-port`](/reference/otium.core/#current-input-port) instead of
taking a port argument, bind `current-input-port` to the string port using
[`with-params`](/reference/otium.core/#with-params). See [Files and I/O](io.md)
for more on ports and string I/O.

For testing graphical interfaces built with `otium.ui`, see [User
interface](../libraries/ui.md).

<!-- generated from testing.md.spec sha256:ca4f0d8c386fd926444f51fd0ee0611b9de8ad95106725291e861ba5bc69ec74 -->
