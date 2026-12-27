# ✨ Namespaces

Once a program grows past a single file, putting every function in one scope
causes name clashes and makes it hard to see which part depends on which. Otium
groups top-level definitions into namespaces, one per file, so each module owns
its names and imports what it needs from other modules.

A namespace is a named table of top-level bindings. Every file starts by
declaring its namespace with [`ns`](/reference/otium.core/#ns), loads other
namespaces with [`require`](/reference/otium.core/#require), and refers to their
bindings through a qualified name like `catalogue/title` or an imported name. If
you have used Clojure, the model is similar: a namespace name maps directly to a
file path on disk.

## The example program

The examples on this page split a small library program across three source
files and a project file:

```text
project.ot
main.ot
src/
  library/
    catalogue.ot
    loans.ot
```

`project.ot` tells Otium where to look for modules:

```otium
;; project.ot
(paths "src")
```

`src/library/catalogue.ot` holds the book catalogue and functions to read it:

```otium
;; src/library/catalogue.ot
(ns library.catalogue)

(def books
  {:sicp {:title "Structure and Interpretation of Computer Programs" :copies 2}
   :little-schemer {:title "The Little Schemer" :copies 1}
   :on-lisp {:title "On Lisp" :copies 1}})

(def (find id)
  (get books id))

(def (title id)
  (let ((book (find id)))
    (when book (book :title))))

(def (copies id)
  (let ((book (find id)))
    (if book (book :copies) 0)))
```

`src/library/loans.ot` tracks active loans and uses the catalogue:

```otium
;; src/library/loans.ot
(ns library.loans
  (:require (library.catalogue :as catalogue)))

(def active {})

(def- (key-for borrower id)
  (str borrower " " id))

(def- (checked-out-count id)
  (for ((_ loan :in active)
        (n :sum 1 :when (eq? (loan :id) id)))
    => n))

(def (available? id)
  (< (checked-out-count id) (catalogue/copies id)))

(def (borrow! borrower id)
  (unless (catalogue/find id)
    (error "unknown book" id))
  (unless (available? id)
    (error "no copies available" id))
  (put! active (key-for borrower id) {:borrower borrower :id id})
  (catalogue/title id))

(def (return! borrower id)
  (put! active (key-for borrower id) nil))
```

`main.ot` runs a few operations against both modules:

```otium
;; main.ot
(ns library.main
  (:require (library.catalogue :as catalogue)
            (library.loans :as loans :refer (borrow! return!))))

(println (borrow! "Ada" :little-schemer))
(println "available?" (loans/available? :little-schemer))
(return! "Ada" :little-schemer)
(println "available?" (loans/available? :little-schemer))
(println "catalogue title:" (catalogue/title :sicp))
```

## Declaring a namespace with `ns`

`(ns library.loans)` switches the current namespace to `library.loans` so the
definitions that follow live there. Without an `ns` form, top-level code runs in
the default `user` namespace.

When another file requires a namespace, Otium turns dots into directory
separators and adds `.ot`:

- `library.catalogue` maps to `library/catalogue.ot`
- `library.loans` maps to `library/loans.ot`

As in Clojure, a file loaded with `require` must declare the exact namespace
name it was loaded under. If `src/library/loans.ot` began with `(ns loans)`
instead of `(ns library.loans)`, requiring `library.loans` would fail with
[`E0206`](/reference/diagnostics/#E0206).

A script passed directly on the command line, like `main.ot`, is not loaded by
`require`, so its path does not have to match its `ns` name. Giving it a name
such as `library.main` keeps its definitions separate from `user`.

## Requiring other namespaces

`require` loads a namespace and makes its bindings available. The usual form
gives the required namespace a short alias with `:as`:

```otium
;; src/library/loans.ot
(ns library.loans)
(require library.catalogue :as catalogue)

;; Call functions through the alias:
(catalogue/copies :sicp)
```

Using `:as` keeps every call site clear: a reader looking at
`(catalogue/copies id)` knows which module defines `copies` without scrolling
back to the top of the file. You can also write the full namespace name,
`(library.catalogue/copies id)`, after requiring it.

For a few functions you call throughout a file, `:refer` imports specific names
so you can call them unqualified:

```otium
;; main.ot
(ns library.main)
(require library.loans :as loans :refer (borrow! return!))

(borrow! "Ada" :little-schemer)
(loans/available? :little-schemer)
```

A single `require` can carry both `:as` and `:refer`, as above, or `:refer` on
its own. Prefer `:as` as your default and keep `:refer` lists short, since
unqualified imports make it harder to trace where a name came from.

Instead of separate `require` forms at the top of a file, you can put them
inside `ns` with a `:require` clause:

```otium
;; main.ot
(ns library.main
  (:require (library.catalogue :as catalogue)
            (library.loans :as loans :refer (borrow! return!))))
```

This keeps a file's name and its dependencies in one place at the top of the
file.

## Where Otium looks for files

When `require` searches for `library/loans.ot`, it checks each configured load
path in order, followed by the current directory (`.`) and `lib`.

For a project, put a `project.ot` file at the project root with a `paths` form
listing the source directories relative to `project.ot`:

```otium
;; project.ot
(paths "src")
```

Otium searches the current directory and its parent directories for
`project.ot`, so you can run the program without extra flags:

```sh
./otium main.ot
```

```text
The Little Schemer
available? #f
available? #t
catalogue title: Structure and Interpretation of Computer Programs
```

For a single run without a `project.ot` file, or to add another directory
temporarily, pass `-L`:

```sh
./otium -L src main.ot
```

You can pass `-L` more than once; directories from `-L` are searched before
those in `project.ot`.

## Private helpers with `def-`

Use [`def-`](/reference/otium.core/#def-) instead of
[`def`](/reference/otium.core/#def) for top-level helpers that belong to a
module's internals, such as `key-for` and `checked-out-count` in
`src/library/loans.ot`:

```otium
;; src/library/loans.ot
(def- (key-for borrower id)
  (str borrower " " id))
```

`def-` is only allowed at top level, not inside a function body. It prevents
another namespace from importing the name with `:refer`:

```otium
(require library.loans :refer (key-for))
;; error [E0204]: cannot refer missing or private module binding
```

`def-` does not block qualified access. Another namespace can still call
`(loans/key-for "Ada" :sicp)` (returning `"Ada :sicp"`) or
`(library.loans/key-for "Ada" :sicp)`. Otium allows qualified access to private
definitions so macro expansions can call private helpers in the namespace where
the macro was defined. Treat `def-` as a signal that a binding is not part of
the module's public interface rather than a hard access boundary.

## Names already in `otium.core`

Every namespace sees the public bindings of [otium.core](/reference/otium.core/)
without requiring it. One of those bindings is
[`find`](/reference/otium.core/#find), which takes a predicate and a sequence.

In `src/library/catalogue.ot`, `library.catalogue` defines its own `find`:

```otium
;; src/library/catalogue.ot
(def (find id)
  (get books id))
```

This is allowed and only affects `library.catalogue`. Inside
`library.catalogue`, a bare `find` calls `library.catalogue/find`, and you can
still reach core's version as `otium.core/find`:

```otium
;; inside library.catalogue
(otium.core/find even? '(1 3 4 5))  ;; => 4
```

Other namespaces are untouched. In `main.ot`, bare `find` is still core's
`find`, while `catalogue/find` calls the catalogue's function:

```otium
;; main.ot
(find even? '(1 3 4 5))             ;; => 4
((catalogue/find :sicp) :title)     ;; => "Structure and Interpretation of Computer Programs"
```

`otium.core` itself is locked once loaded, so defining `find` in your namespace
shadows core's name there without altering core. Because hiding a core name can
surprise a reader of that file, `otium lint` reports a
[`L0204`](/reference/diagnostics/#L0204) warning when a top-level definition
shadows a core binding.

## Loaded once, linked live

In the library program, both `src/library/loans.ot` and `main.ot` require
`library.catalogue`. Otium loads and evaluates `src/library/catalogue.ot` only
the first time it is required; later `require` forms reuse the already loaded
namespace.

References between namespaces are live. `library.loans/available?` looks up
`catalogue/copies` through the `library.catalogue` namespace rather than copying
the function at load time. If `library.catalogue/copies` is redefined in a
running session, the next call to `(loans/available? :sicp)` sees the new
definition automatically. See [Live programming](live-programming.md) for
reloading files and updating a running program.

<!-- generated from namespaces.md.spec sha256:841b709ef6838d939ae99e12161af49df9072a51c6c63e2c707ab931c30beaad -->
