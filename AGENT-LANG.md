# Writing Otium

Agent-generated guide to idiomatic Otium. Otium is a small, Scheme-derived
Lisp with Clojure-inspired namespaces and Janet-inspired practical collections.
Prefer expressing features in Otium over adding runtime escape hatches.

## Everyday forms

- Use `.ot` files, kebab-case names, `?` for predicates, and `!` for mutation.
  Calls, lexical closures, quotation, and tail calls follow the Scheme tradition.
- Define values with `(def name value)`, functions with
  `(def (name arg ...) body ...)`, and anonymous functions with `(fn (arg ...) body ...)`.
  Use `def`, not `define` or the removed `defn`. The last body expression is the
  result. Optional docstrings follow the function parameter list or precede a
  value: `(def limit "Maximum entries." 100)`.
- **Plain `let` is sequential**, like Scheme's `let*`:
  `(let ((x 10) (y (+ x 2))) y)` returns `12`. Use parenthesized binding pairs.
  Named `let` is the usual tail-recursive loop; its initializers see the
  outer scope, so compute dependent initial values in a surrounding plain `let`.
- Optional positional parameters follow `&optional` as `(name default)` pairs
  in `fn`, `def` and `def-`. Defaults run only when omitted, left to right,
  and see preceding parameters. Explicit `nil` is supplied, not omitted.
  Optional and rest parameters cannot be combined.
- Rest parameters accept Scheme dotted syntax `(fn (x . rest) ...)`,
  `(fn (x & rest) ...)`, or a single symbol `(fn args ...)`. Rest values are
  lists. The `rest-arguments` lint rule warns on runtime rest parameters;
  suppress it with a reason for genuinely variadic APIs.
- Use `if`, `cond`, `and`, `or`, `when`, and `unless`; `begin` groups expressions.
  `and` and `or` short-circuit and return values. Use `set!` to change a binding,
  `while` for a stateful loop, and `(dotimes (i count) ...)` for indexed repetition.
- **Prefer `for` for loops that walk or build things.** Clauses step in
  lockstep: drivers `(x :in seq)`, `(k v :in table)`, `(i :range [start] end
  [step])`, `(x := init next)`; accumulators `(name :collect expr)`,
  `(name :collect-array expr)` and `(name :sum expr)`, each with optional
  `:when test`. `:in` takes lists, arrays and strings.
  `(for ((x :in xs) (out :collect (* x x))) => out)`.
  A named loop `(for next (...) => final body ...)` goes round only when the
  body calls `(next)` in tail position; not calling it returns the body's
  value, and `(next :done)` steps once more and returns `final`.
- **Only `nil` and `#f` are falsy.** `nil` is distinct from the empty list `'()`;
  empty lists, zero, and empty strings are truthy. Use `nil?` for missing values
  and `null?` for an empty list. An `if` without an alternative returns `nil`.

## Data and collections

- Use `'symbol` for symbol data, `:keyword` for self-evaluating tags and keys,
  `'(a b)` for literal lists, and `(list a b)` to evaluate the elements.
  `cons`, `car`, and `cdr` retain their Scheme roles.
- `[a b]` constructs a mutable array; `{:name value :count 0}` constructs a
  mutable, insertion-ordered table. Elements, keys, and values are evaluated.
  Square brackets are array syntax, not general substitutes for parentheses.
- `(get collection key)` returns `nil` when absent; supply a third argument for
  a default. Arrays use zero-based indexes. Tables, arrays, and keywords are
  callable: `(settings :size)`, `(items 0)`, `(:size settings)`.
- `(put! collection key value)` mutates; `(put collection key value)` updates a
  shallow copy. `push!` and `pop!` mutate arrays. **Putting `nil` in a table deletes
  the key**; use `#f` when a stored false value is needed. Shared mutable values
  stay shared, and `copy` is shallow. `assoc` means association-list lookup.
- Use `equal?` to compare strings, bytevectors, lists and arrays by contents,
  `eq?` for identity, and `=` for numbers only. **Tables, records and class instances are
  `equal?` only to themselves**; compare their fields, or for tables
  their `str` text in tests.
- Prefer `map`, `filter`, and `(reduce f initial sequence)` for transformations;
  `for-each` is for effects. `map` takes one sequence. `map`, `filter`, `take`,
  `drop`, and sorting preserve list/array kind. `range` excludes its end.
  `append` and list helpers expect proper lists, including `append`'s final input;
  use `concat` to join arrays. `map`, `filter` and `for-each` don't walk
  tables or strings: use `for`, or `keys` and `values`, which return arrays.
- Use `match` to unpack structured data: names bind, `_` ignores, and quoted
  symbols match literally. For example,
  `(match event ({:kind :move :x x} x) (_ nil))`. List patterns are written
  `(list a b & rest)`; array patterns can only ignore the rest, with `& _`.
  A guard follows the pattern: `(n :when (odd? n) ...)`. With no matching
  clause, `match` raises an error.
- `(str x ...)` joins the display forms of any values. `string-append` takes only
  strings, and `string-join` takes the separator first:
  `(string-join ", " ["a" "b"])`. Strings are immutable; build long ones with
  `buffer`, `buffer-push!` and `buffer->string`.
- `/` keeps exact integer results but returns floats for fractional results:
  `(/ 6 3)` is `2`, `(/ 3 2)` is `1.5`. Do not assume Scheme rational division.
  Integers can be any size. Ones past `[-2^62, 2^62-1]` (`[-2^30, 2^30-1]` on
  32-bit machines) are objects, so compare integers with `=` or `equal?`,
  not `eq?`.

## Records and classes

- Use a table for loose data, a record for a fixed set of fields, and a class
  when behavior depends on the kind of value or the slots may change in a
  running program. Misspelled fields and slots are errors. Read them with
  `(point :x)` and assign with `(set! (point :x) 3)`.
- `(defrecord LayoutStyle (width height))` defines
  `(make-layout-style :width 1 :height 2)`, `layout-style?`,
  `layout-style-width` and `set-layout-style-width!`. `:immutable #t` and
  `:prefix name` are options. A record's fields cannot change on reload.
- `(defclass Room name (visited :init #f))` declares slots; `(make Room :name
  "Hall")` constructs one. Slots without `:init` are required. Existing
  instances pick up a redefined class's slots.
- Classes cannot extend classes, only a `defabstract` type, with `:is`; slots
  are not inherited. Dispatch with `(defgeneric (area shape))` and
  `(defmethod (area (shape Circle)) ...)`. See [classes](docs/guide/classes.md).

## Namespaces and live code

- Start a module with `(ns app.worker)`. Load dependencies with
  `(require app.tools :as tools)` and call `(tools/work ...)`. Dots map to
  directories: `app.tools` lives in `app/tools.ot` under a load path. The file's
  namespace must match the requested module name.
- The library has two namespaces, always on the load path. `otium.*` works with
  nothing else installed, apart from the operating system. `ext.*`, in `lib/ext/`,
  may need another library: SDL, SQLite, libghostty-vt (`ext.ghostty`), or Mbed
  TLS (`ext.http`, and `ext.llm` on top of it). `ext` may require `otium`, never the reverse. `otium.ui` has
  widgets, `ext.ui.window` shows them in windows, and `otium.tui` in a terminal.
- `:refer (name ...)` imports selected names; aliases keep dependencies explicit.
  Grouped requires and `(ns app.worker (:require (app.tools :as tools)))` also work.
  Use `def-` for private namespace helpers.
- Load paths come from `-L`, `OTIUM_PATH`, and the nearest `project.ot` in the
  current directory or above it, as in `(paths "src")`.
- `otium.core` is locked: its names cannot be redefined or `set!`. Defining a
  core name in your own namespace hides it there, and lint warns.
- Namespace references are live: existing callers see a redefined function.
  Use `defonce` for state that should survive reloading, and ordinary `def` for
  code that should be replaced.
- A saved function value keeps its old code. For a retained callback that should
  follow redefinition, use `(fn args (apply tools/handler args))`.
- `(require app.tools :as tools :reload)` reevaluates the module. Reload preserves
  `defonce` state, leaves deleted definitions behind, and is not atomic: forms
  before an error have already taken effect. Macro changes require reexpanding
  callers, usually by reloading their definitions.
- To change a program that is already running with `--dev` or under
  `./otium serve FILE`, use `tools/otium-dev` (`load`, `eval`, `events`,
  `capture`) instead of restarting it.

## Macros, recovery, and host boundaries

- Macros use `(defmacro name (args ...) body ...)`. They receive unevaluated
  datums and return code. Write templates with ``#` ``, comma, and comma-at:
  ``#`(helper ,x)`` qualifies `helper` with the namespace the template is
  written in, so the expansion works from any namespace, reaches `def-`
  helpers, and is not captured by the caller's locals. Name bindings the
  expansion introduces `name#`, as in ``#`(let ((v# ,x)) (+ v# v#))``; a bare name
  there is an error. Quoted symbols stay bare; write `,'name` to refer to
  the caller's `name` on purpose. Plain backquote is for data.
- Catch errors with `(try expression (catch (error? problem) ...))`.
  Conditions are normally tables; use `condition-message` and `condition-type`
  to inspect them. Raise your own with `(error {:type 'config-error :message
  "..."})` and catch that type with `((type-pred 'config-error) problem)`. Any
  value can be raised; `(catch problem ...)` catches everything.
  `handler-bind` and `restart-case` support recovery at the signaling site.
  `(defer expression cleanup ...)` runs cleanup on return or unwinding.
  `(with ((port (open-input-file path))) ...)` closes what it binds.
- Use `(defparam setting initial)` and `(with-params ((setting value)) ...)`
  for dynamically scoped settings; `(setting)` reads the current value.
- Load optional helpers explicitly: `(require otium.extra :as extra)` provides
  `extra/->`, `extra/->>`, `extra/partial`, `extra/comp`, `extra/group-by`, and
  `extra/frequencies`. Others include `otium.json`, `otium.process`,
  `otium.socket`, `otium.bytes`, `otium.ffi`, `ext.http`, and `ext.sqlite`.
- `otium.thread` provides threads that take turns on one native thread:
  `spawn`, `join`, `sleep`, `with-lock`, and `group`. Actors are in the same
  namespace (there is no `otium.actor`): `send`, `receive`, `call`, and
  `monitor`. Waiting parks one thread; a blocking foreign call stops them all.
- Run a file with `./otium path/to/program.ot`; arguments for the program go
  after `--`. Check `(describe 'name)`, the [shared prelude](lib/otium/core.ot),
  and the [language guide](docs/index.md) before assuming a familiar Scheme
  or Clojure API exists or has the same contract.

## Tests

- `just build` builds the runtime; `just test` builds and runs the tests, and
  `just test NAME` runs those whose names start with `NAME`.
- Write checks with `(require otium.test :refer (check fails? report))`:
  `(check "label" expected actual)`, then `(report "name")` at the end. A failed
  check exits with status 1.

## Diagnostics and lint

- Run `just fmt` and `just lint` to format and check all the Otium source, or
  `./otium fmt path/to/file.ot` and `./otium lint path/to/file.ot` for selected
  files. The commit hook rejects unformatted files and lint warnings in `lib`,
  `examples`, and `benchmarks`.
- `./otium explain E0201` explains an error code; `./otium explain L0201`
  explains a lint rule. `./otium lint --rules` lists the rules and defaults.
- Deny-level findings fail the command. Add `--deny-warnings` to fail on
  warnings too, or `--format=short` / `--format=json` for tool output.
- Suppress a rule for the next form with `;; lint: allow(if-chain) reason`,
  or put the comment at the end of the form's first line. For a whole file,
  put `;; lint: allow-file(if-chain) reason` before the first form.
  Give a concrete reason; unknown rules and missing reasons are errors.
- Project defaults use `(lint :allow (if-chain) :deny (unused-binding))` in
  `project.ot`. Command-line `--allow RULE`, `--warn RULE`, and `--deny RULE`
  override those defaults.
- Name checks load dependencies and evaluate macros during expansion. Use
  `--no-expand` for syntax checks without loading the program's dependencies.
