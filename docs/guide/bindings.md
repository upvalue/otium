# ✨ Bindings

Programs give names to values so later expressions can refer to them. In Otium,
a binding pairs a name with a value in a scope: either at the top level of the
current namespace, where any expression in the file (and its callers) can see
it, or locally inside a single expression.

If you know Scheme, two differences show up immediately: Otium uses
[`def`](/reference/otium.core/#def) instead of `define`, and plain
[`let`](/reference/otium.core/#let) is sequential like Scheme's `let*`.

## Top-level definitions with `def`

Use `def` to bind a name in the current namespace. An optional docstring goes
between the name and the value. You can read a binding's docstring at runtime by
passing its quoted name to [`describe`](/reference/otium.core/#describe):

```otium
(def fare "Price of a single crossing, in euros." 4)
(def seats 40)
(def passengers 0)

(describe 'fare)
;; => "user/fare: Price of a single crossing, in euros."
```

When a binding has no docstring, `describe` returns `"no documentation"` after
the name.

The same `def` form also defines functions when you wrap the name and its
parameters in parentheses:

```otium
(def (crossing-takings count)
  "Ticket income for count passengers."
  (* count fare))

(crossing-takings 12)
;; => 48
```

See [Functions](functions.md) for parameters, optional arguments, and anonymous
functions.

## Local bindings with `let`

Use `let` when a name is only needed inside one expression. Bindings are written
as `(name value)` pairs and evaluated in order, so a later binding can use an
earlier one:

```otium
(let ((sold 28)
      (empty (- seats sold))
      (takings (* sold fare)))
  {:empty empty :takings takings})
;; => {:empty 12 :takings 112}
```

A local binding can reuse the name of an outer binding. It hides the outer name
only inside the `let` body and leaves the outer binding untouched:

```otium
(let ((fare 2))
  (* 10 fare))
;; => 20

fare
;; => 4
```

Putting a name right after `let`, before the binding list, turns it into a
recursive loop; see [Loops](loops.md).

## Changing a binding with `set!`

Use [`set!`](/reference/otium.core/#set!) to make an existing top-level or local
binding refer to a new value. It returns the new value:

```otium
(set! passengers (+ passengers 12))
;; => 12

passengers
;; => 12
```

`set!` changes which value a name points to. Mutating a table or array with
[`put!`](/reference/otium.core/#put!) changes the contents of the collection
itself, so every name bound to that collection sees the change:

```otium
(def crossing {:passengers 12 :takings 48})
(def latest crossing)

(put! latest :passengers 15)
crossing
;; => {:passengers 15 :takings 48}

(set! latest {:passengers 9 :takings 36})
crossing
;; => {:passengers 15 :takings 48}
latest
;; => {:passengers 9 :takings 36}
```

After `put!`, both `crossing` and `latest` show `15` because they point to the
same table. After `set!`, only `latest` points to the new table while `crossing`
keeps the old one. See [Data structures](data-structures.md) for modifying
tables and arrays.

## Keeping state across reloads with `defonce`

Otium programs are often edited and reloaded while they run. Re-evaluating a
file runs every `def` again, which replaces its value. That is what you want for
code and constants like `fare`, since an updated price should take effect right
away, but it would wipe out running state like `passengers`.

Use [`defonce`](/reference/otium.core/#defonce) for bindings that should be
initialized only if they do not already exist. On a later load, `defonce` keeps
the existing value and skips the initializer:

```otium
(def fare 5)
(defonce passengers 0)

fare
;; => 5
passengers
;; => 12
```

Here `fare` updates to `5`, while `passengers` stays at `12` from earlier. See
[Live programming](live-programming.md) for reloading files and updating running
programs.

## Core names, private definitions, and dynamic settings

The bindings in [otium.core](/reference/otium.core/) are locked: you cannot
redefine them in `otium.core` or change them with `set!`. A namespace can still
define its own function or value with the same name using `def`, which shadows
the core name inside that namespace without affecting any other namespace.

For definitions that stay private to a namespace, see
[Namespaces](namespaces.md). For settings that a caller can override temporarily
across function calls, see [Dynamic params](params.md).

<!-- generated from bindings.md.spec sha256:7519940305c3efbfd3e2575b2862ef824aba26a56818e1259aeda86f4eb17597 -->
