# ✨ Syntax

Otium code is written as parenthesized expressions, much like Scheme. Three
differences show up on the first page of any real program: square brackets
`[...]` build arrays, braces `{...}` build tables, and `nil` is its own value
rather than the empty list `'()`.

Here is a short program that uses most of the syntax on this page:

```otium
;; Describe a book entry.
(def book
  {:title "The Little Schemer"
   :year 1996
   :tags ["lisp" "recursion"]})

(def (label entry)
  (str (get entry :title) " (" (get entry :year) ")"))

(label book)           ; => "The Little Schemer (1996)"
```

The rest of this guide takes that program apart piece by piece.

## Calls and lists

Everything wrapped in parentheses is a list. When Otium evaluates a list, the
first item says what to do:

- It can name a special form, such as [`def`](/reference/otium.core/#def) in
  `(def book ...)` and `(def (label entry) ...)`.
- It can name a macro, which transforms the unevaluated forms inside the list
  before they run.
- Otherwise, it is a function call. Otium evaluates the arguments and passes
  them to the function.

In `(str (get entry :title) " (" (get entry :year) ")")`, the two
[`get`](/reference/otium.core/#get) calls run first, and their results are
passed with the literal strings to [`str`](/reference/otium.core/#str).

Whitespace (spaces, tabs, and newlines) separates items. Unlike Clojure, commas
are not whitespace; `,` is part of quoting syntax.

Comments start with `;` and run to the end of the line. Otium has no block
comment syntax. By convention, `;;` starts a full-line comment and `;` starts a
comment at the end of a line of code.

## Direct values

Some forms evaluate to themselves without looking anything up:

- Numbers include integers like `1996` or `-42` and floating-point numbers like
  `3.14`.
- Strings are enclosed in double quotes, like `"The Little Schemer"`. They can
  span multiple lines and support common escapes such as `\n` (newline), `\t`
  (tab), `\"` (double quote), and `\\` (backslash).
- Characters start with `#\`, followed by a character or a short name, such as
  `#\a`, `#\space`, and `#\newline`.
- Booleans are `#t` (true) and `#f` (false).
- `nil` represents a missing or absent value. It is distinct from `#f` and from
  the empty list `'()`. Only `nil` and `#f` are falsy; `'()`, `0`, and `""` are
  all truthy.

```otium
(eq? nil '())             ; => #f
(if '() "truthy" "falsy") ; => "truthy"
(if nil "truthy" "falsy") ; => "falsy"
```

Two other atomic forms look similar to each other:

- Symbols are names such as `book`, `label`, or `string-length`. They can
  contain letters, digits, hyphens, `?`, `!`, and `/` (for namespace-qualified
  names like `tools/work`). Evaluating a symbol looks up its binding.
- Keywords start with a colon, like `:title`, `:year`, and `:tags`. They
  evaluate to themselves and are commonly used as table keys and tags.

See [Strings, symbols and keywords](strings.md) for working with these values,
and [Values and types](values.md) for the full type model.

## Arrays and tables

Square brackets `[...]` build a mutable array, and braces `{...}` build a
mutable, insertion-ordered table of key-value pairs. In the opening program,
`["lisp" "recursion"]` is an array of two strings, and
`{:title ... :year ... :tags ...}` is a table with three entries. A table
literal must have an even number of forms inside the braces.

The reader turns `[a b]` into `(array a b)` and `{k v}` into `(table k v)` (see
[`array`](/reference/otium.core/#array) and
[`table`](/reference/otium.core/#table)). Because they are calls, everything
inside them is evaluated, unlike a quoted list:

```otium
(def year 1996)

[year (+ year 1)]             ; => [1996 1997]
{:year year :next (+ year 1)} ; => {:year 1996 :next 1997}
'(year (+ year 1))            ; => (year (+ year 1))
```

Each time `[...]` or `{...}` runs, it allocates a fresh collection. Two array
literals with the same elements are not identical under
[`eq?`](/reference/otium.core/#eq?), though they match under
[`equal?`](/reference/otium.core/#equal?):

```otium
(eq? [1 2] [1 2])      ; => #f
(equal? [1 2] [1 2])   ; => #t
```

Square brackets are always array constructors, not interchangeable with
parentheses as they are in some Schemes. Forms such as
[`let`](/reference/otium.core/#let) take parentheses for their bindings:

```otium
(let ((title (get book :title))
      (year (get book :year)))
  (str title ", " year))     ; => "The Little Schemer, 1996"
```

Writing `[title (get book :title)]` there would try to build an array instead of
a binding pair. See [Data structures](data-structures.md) for working with
lists, arrays, and tables.

## Quoting

A leading single quote `'` is shorthand for
[`quote`](/reference/otium.core/#quote). It stops evaluation and returns the
following datum as data:

```otium
'book                  ; => book
'(1 2 3)               ; => (1 2 3)
'()                    ; => ()
'[1 2]                 ; => (array 1 2)
```

Notice the last line: because the reader turns `[1 2]` into `(array 1 2)`,
quoting it produces that list rather than an array.

A leading backquote `` ` `` is shorthand for
[`quasiquote`](/reference/otium.core/#quasiquote). It builds data like `'`,
except that `,expr` evaluates `expr` and inserts its result, and `,@expr`
evaluates a list expression and splices its elements into the surrounding list:

```otium
(def extra '("macros" "closures"))

`(topics :year ,(+ 1995 1) ,@extra)
; => (topics :year 1996 "macros" "closures")
```

Use plain backquote `` ` `` for building data. For writing macros, Otium has a
second template form, `` #` `` (shorthand for
[`syntax-quote`](/reference/otium.core/#syntax-quote)), which resolves symbol
names in the namespace where the template is written. See [Macros](macros.md)
for how it works.

<!-- generated from syntax.md.spec sha256:612c3769b84f1cb65f30905ac8db8db9b54b7f5654c6b12cd9780e5db90a2969 -->
