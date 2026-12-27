# ✨ Lint and diagnostics

When you run an Otium program and something fails, Otium prints an error report
explaining what went wrong at that point in the run. Lint works earlier:
`otium lint` inspects your source files for likely mistakes without running the
program's own work, so it can catch problems in branches that a test run never
reached.

The examples below follow one file, `postage.ot`, that computes postage for a
batch of parcels. It has a runtime bug and a few lint findings that we will find
and fix one at a time.

```otium
(def (base-rate grams)
  (if (<= grams 500)
      4
      (if (<= grams 2000)
          8
          15)))

(def (express-fee grams)
  (if (<= grams 1000)
      6
      12))

(def (parcel-postage parcel)
  (let ((grams (get parcel :grams))
        (zone (get parcel :zone))
        (express? (get parcel :express #f)))
    (+ (base-rate grams)
       (if express?
           (expres-fee grams)
           0))))

(def (batch-postage . parcels)
  (reduce (fn (total parcel) (+ total (parcel-postage parcel))) 0 parcels))

(println (batch-postage {:grams 400 :zone :local}
                        {:grams "1200" :zone :remote}))
```

## Reading an error report

Run `postage.ot` with `otium postage.ot`:

```text
error[E0401]: `<=` expected a real number, got "1200"
 --> postage.ot:2:7
  |
2 |   (if (<= grams 500)
  |       ^^^^^^^^^^^^^^
  |
  = note: in `base-rate`
  = note: called from `parcel-postage` at postage.ot:17:8
  = note: called from postage.ot:23:39
  = note: called from postage.ot:25:10
  = note: run `otium explain E0401` for details
```

Each part of the report helps you trace the failure back to its cause:

- The header starts with the severity and diagnostic code, `error[E0401]`
  ([`E0401`](/reference/diagnostics/#E0401)), followed by the message. Here `<=`
  received the string `"1200"` where it needed a number.
- The location line `--> postage.ot:2:7` gives the file, line number, and column
  where the failure happened. The snippet underneath underlines the expression
  `(<= grams 500)`.
- The `= note:` lines walk outward through the calls that led here: `base-rate`
  was called from `parcel-postage` on line 17, which was called from the
  anonymous function inside `batch-postage` on line 23, which was called from
  line 25.

Following those notes back to line 25 points to `{:grams "1200" :zone :remote}`,
where `"1200"` was written as a string instead of a number.

For more context on any diagnostic code, run `otium explain`:

```text
$ otium explain E0401
E0401: wrong type of argument

A built-in operation received a value of a type it does not accept. Remember that only `nil` and `#f` are false, that `nil` is not the empty list, and that `get` returns `nil` for a missing key.

Example:

(car nil)

Corrected:

(if (pair? xs) (car xs) nil)
```

`otium explain` accepts error codes like `E0401`, lint codes like `L0001`, and
lint rule names like `if-chain`. To catch and recover from runtime errors inside
your program, see [Errors and recovery](errors.md).

Change `"1200"` to `1200` on line 26 and run `otium postage.ot` again:

```text
12
```

## Running lint

The program now prints `12` and exits cleanly, because neither test parcel sets
`:express` to `#t`. Run `otium lint postage.ot` to check the whole file:

```text
warning[L0001 if-chain]: `if` in the else branch of an `if`; use `cond`
 --> postage.ot:2:3
  |
2 |   (if (<= grams 500)
  |   ^^^^^^^^^^^^^^^^^^
  |
  = note: run `otium explain L0001` for details

warning[L0202 unused-binding]: `zone` is bound but never used
  --> postage.ot:15:10
   |
15 |         (zone (get parcel :zone))
   |          ^^^^
   |
   = note: run `otium explain L0202` for details

error[L0201 unbound-name]: unbound name `expres-fee`
  --> postage.ot:19:13
   |
19 |            (expres-fee grams)
   |             ^^^^^^^^^^
   |
   = note: run `otium explain L0201` for details

warning[L0401 rest-arguments]: rest parameters build a list of extra arguments; use &optional for defaults
  --> postage.ot:22:21
   |
22 | (def (batch-postage . parcels)
   |                     ^
   |
   = note: run `otium explain L0401` for details

lint: 1 errors, 3 warnings
```

A lint finding uses the same layout as an error report, with the rule's name
next to its code. In `error[L0201 unbound-name]`, `error` is the severity,
`L0201` is the code, and `unbound-name` is the rule name you use to configure or
silence it. The location `postage.ot:19:13` underlines `expres-fee`, a typo that
would have raised [`E0201`](/reference/diagnostics/#E0201) the first time a
parcel asked for express shipping.

Lint checks for several kinds of problems:

- Correctness bugs, such as [`L0201`](/reference/diagnostics/#L0201)
  (`unbound-name`), which catches names that are not defined in scope.
- Suspicious code, such as [`L0202`](/reference/diagnostics/#L0202)
  (`unused-binding`) for a local variable that is never read, or definitions
  that hide a core binding.
- Style and foreign-Lisp habits, such as
  [`L0001`](/reference/diagnostics/#L0001) (`if-chain`) for nested `if` ladders,
  or Scheme and Clojure forms like `define` and square-bracket `let` bindings.

Run `otium lint --rules` to see every rule with its code, group, and default
level:

```text
$ otium lint --rules
L0001 if-chain (style, warn): if in the else branch of an if
L0002 liftable-function (style, warn): nested function has no captures
L0101 foreign-definition (foreign, warn): Scheme or Clojure definition form
L0102 bracket-bindings (foreign, deny): square brackets used as a binding list
L0201 unbound-name (correctness, deny): name is not defined
L0202 unused-binding (suspicious, warn): local binding is never used
L0203 non-tail-loop-call (suspicious, warn): a named for loop's name is called outside tail position
L0204 shadowed-core-name (suspicious, warn): top-level definition hides a core name
L0205 shadowed-literal (suspicious, warn): local binding hides the table or array constructor
L0301 missed-unquote (correctness, warn): local name inside a #` template
L0302 captured-binding (suspicious, warn): template binds a literal name around inserted code
L0303 template-namespace-ref (suspicious, warn): template refers to a definition by its bare name
L0304 self-qualified-template (style, warn): template qualifies a name with its own namespace
L0305 expansion-side-effect (suspicious, warn): macro changes state while expanding
L0900 expansion-failed (correctness, warn): lint could not expand a form
L0901 unused-suppression (suspicious, warn): suppression comment suppressed nothing
L0902 unexplained-suppression (suspicious, deny): suppression comment without a reason
L0903 unknown-rule (correctness, deny): suppression names an unknown rule
L0401 rest-arguments (performance, warn): rest parameters allocate argument lists
```

## Exit status and failing on warnings

Every rule has one of three levels: `allow` turns it off, `warn` prints a
warning, and `deny` prints an error. By default, `otium lint` exits with status
`1` when any `deny` rule fires, and status `0` when only warnings appear. The
run above exited with status `1` because `unbound-name` is a `deny` rule.

Fix the three clear mistakes in `postage.ot`: rewrite `base-rate` with `cond`,
remove the unused `zone` binding in `parcel-postage`, and spell `express-fee`
right.

```otium
(def (base-rate grams)
  (cond
    ((<= grams 500) 4)
    ((<= grams 2000) 8)
    (else 15)))

(def (express-fee grams)
  (if (<= grams 1000)
      6
      12))

(def (parcel-postage parcel)
  (let ((grams (get parcel :grams))
        (express? (get parcel :express #f)))
    (+ (base-rate grams)
       (if express?
           (express-fee grams)
           0))))

(def (batch-postage . parcels)
  (reduce (fn (total parcel) (+ total (parcel-postage parcel))) 0 parcels))

(println (batch-postage {:grams 400 :zone :local}
                        {:grams 1200 :zone :remote}))
```

Running `otium lint postage.ot` now reports only the
[`L0401`](/reference/diagnostics/#L0401) (`rest-arguments`) warning and exits
with status `0`:

```text
warning[L0401 rest-arguments]: rest parameters build a list of extra arguments; use &optional for defaults
  --> postage.ot:20:21
   |
20 | (def (batch-postage . parcels)
   |                     ^
   |
   = note: run `otium explain L0401` for details

lint: 0 errors, 1 warnings
```

In a script or commit check where warnings should fail the build too, add
`--deny-warnings`:

```text
$ otium lint --deny-warnings postage.ot
warning[L0401 rest-arguments]: rest parameters build a list of extra arguments; use &optional for defaults
  --> postage.ot:20:21
   |
20 | (def (batch-postage . parcels)
   |                     ^
   |
   = note: run `otium explain L0401` for details

lint: 0 errors, 1 warnings
```

With `--deny-warnings`, that command exits with status `1`.

## Silencing a rule

Most findings are best resolved by changing the code, as with `if-chain`,
`unused-binding`, and `unbound-name` above. Sometimes a rule warns about a
pattern you chose on purpose. Here `batch-postage` is meant to accept any number
of parcels as arguments, so `&optional` does not fit.

Put a `;; lint: allow(RULE) reason` comment directly above the form (or at the
end of its first line) to silence the rule for that form:

```otium
;; lint: allow(rest-arguments) variadic API for callers passing any number of parcels
(def (batch-postage . parcels)
  (reduce (fn (total parcel) (+ total (parcel-postage parcel))) 0 parcels))
```

The reason after the closing parenthesis is mandatory: omitting it is an error
([`L0902`](/reference/diagnostics/#L0902)), and naming a rule that does not
exist is an error ([`L0903`](/reference/diagnostics/#L0903)). If you later
change the code so the rule no longer fires, lint warns about the leftover
comment ([`L0901`](/reference/diagnostics/#L0901)). To silence a rule for an
entire file, place `;; lint: allow-file(RULE) reason` before the file's first
form.

Now `otium lint --deny-warnings postage.ot` prints nothing and exits with status
`0`.

## Project settings in `project.ot`

To change rule defaults for every file in a project, add a `lint` form to
`project.ot` in the project directory (or a parent directory). See
[Namespaces](namespaces.md) for how `project.ot` also sets load paths.

```otium
(paths "src")
(lint :allow (if-chain)
      :deny (unused-binding))
```

With that `project.ot` beside `postage.ot`, `if-chain` is silent and
`unused-binding` becomes an error that fails the command:

```text
error[L0202 unused-binding]: `zone` is bound but never used
  --> postage.ot:10:10
   |
10 |         (zone (get parcel :zone)))
   |          ^^^^
   |
   = note: run `otium explain L0202` for details

lint: 1 errors, 0 warnings
```

Command-line flags `--allow RULE`, `--warn RULE`, and `--deny RULE` override
both the built-in defaults and `project.ot` for a single run.

## Macro expansion and `--no-expand`

To check names such as `unbound-name` and `unused-binding`, lint needs to see
what macros expand into. It loads the namespaces the file requires and evaluates
the file's own `defmacro`, function, and type definitions so it can expand each
form, without running the rest of the file's top-level expressions.

If you want to run syntax checks without loading dependencies or running macros,
pass `--no-expand`:

```text
$ otium lint --no-expand postage.ot
warning[L0001 if-chain]: `if` in the else branch of an `if`; use `cond`
 --> postage.ot:2:3
  |
2 |   (if (<= grams 500)
  |   ^^^^^^^^^^^^^^^^^^
  |
  = note: run `otium explain L0001` for details

warning[L0401 rest-arguments]: rest parameters build a list of extra arguments; use &optional for defaults
  --> postage.ot:22:21
   |
22 | (def (batch-postage . parcels)
   |                     ^
   |
   = note: run `otium explain L0401` for details

lint: 0 errors, 2 warnings
```

With `--no-expand`, syntax rules like `if-chain` and `rest-arguments` still run,
while name checks that depend on macro expansion are skipped.

To keep indentation and spacing consistent alongside lint, run
`otium fmt postage.ot` to format a file in place, or
`otium fmt --check postage.ot` to check whether formatting would change it.

<!-- generated from lint.md.spec sha256:391fa435b9813de4f221ec7fb8abee470e2ae2b7af7182d9b9f1a83bfd65761d -->
