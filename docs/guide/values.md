# ✨ Values and types

Otium is dynamically typed: values carry their type at runtime, and bindings can
hold any value. Most of the types look familiar if you have used Scheme or
Clojure, though a few details behave differently: `nil` and `'()` are separate
values, numbers have no rationals or bignums, and `equal?` treats tables,
records, and class instances by identity.

## Kinds of value

These are the values you use in everyday Otium code:

| Kind | Example | Predicate |
| --- | --- | --- |
| Nil | `nil` | [`nil?`](/reference/otium.core/#nil?) |
| Boolean | `#t`, `#f` | [`boolean?`](/reference/otium.core/#boolean?) |
| Integer | `42` | [`int?`](/reference/otium.core/#int?) |
| Float | `3.14` | [`float?`](/reference/otium.core/#float?) |
| Character | `#\a` | [`char?`](/reference/otium.core/#char?) |
| String | `"hello"` | [`string?`](/reference/otium.core/#string?) |
| Symbol | `'alpha` | [`symbol?`](/reference/otium.core/#symbol?) |
| Keyword | `:size` | [`keyword?`](/reference/otium.core/#keyword?) |
| List and pair | `'(1 2 3)`, `'()` | [`list?`](/reference/otium.core/#list?), [`pair?`](/reference/otium.core/#pair?), [`null?`](/reference/otium.core/#null?) |
| Array | `[1 2 3]` | [`array?`](/reference/otium.core/#array?) |
| Table | `{:a 1 :b 2}` | [`table?`](/reference/otium.core/#table?) |
| Function | `(fn (x) (+ x 1))` | [`procedure?`](/reference/otium.core/#procedure?) |
| Record | `(make-point :x 1 :y 2)` | [`record?`](/reference/otium.core/#record?) |
| Class instance | `(make Counter)` | [`instance?`](/reference/otium.core/#instance?) |

Arrays, tables, records, class instances, and pairs can be changed in place.
Records can opt out of mutation when defined with `:immutable #t`, and pairs are
usually treated as immutable even though `set-car!` and `set-cdr!` exist. Every
other value in the table (including strings, numbers, symbols, and keywords) is
immutable.

Several of these types have their own guides:

- Lists, arrays, and tables are covered in [Data
  structures](data-structures.md).
- Strings, characters, symbols, and keywords are covered in [Strings, symbols
  and keywords](strings.md).
- Records and class instances are covered in [Records and classes](classes.md).

## What counts as false

Only two values count as false in conditionals such as `if`, `cond`, `and`,
`or`, `when`, `unless`, and [`not`](/reference/otium.core/#not): `nil` and `#f`.
Everything else is true, including zero, the empty string, the empty list, empty
arrays, and empty tables.

```otium
(if nil 'yes 'no)  ; => no
(if #f 'yes 'no)   ; => no
(if 0 'yes 'no)    ; => yes
(if "" 'yes 'no)   ; => yes
(if '() 'yes 'no)  ; => yes
(if [] 'yes 'no)   ; => yes
(if {} 'yes 'no)   ; => yes
```

Unlike Scheme (where only `#f` is false and there is no `nil`) and Common Lisp
(where `nil` and `'()` are the same value), Otium keeps `nil` and `'()`
separate. `nil` represents a missing value, such as what `get` returns when a
key is absent or what `if` returns without an else branch. `'()` is the empty
list.

Use `nil?` to test for a missing value and `null?` to test for an empty list:

```otium
(nil? nil)   ; => #t
(nil? '())   ; => #f
(null? '())  ; => #t
(null? nil)  ; => #f
```

## Numbers

Otium has two numeric types: integers and 64-bit IEEE floating-point numbers.
Both satisfy [`number?`](/reference/otium.core/#number?). Unlike Scheme, Otium
has no exact rational type and no arbitrary-precision bignums.

Division with [`/`](/reference/otium.core/#/) returns an integer when two
integers divide evenly, and a float when there is a remainder. To discard the
remainder and stay with integers, use
[`quotient`](/reference/otium.core/#quotient):

```otium
(/ 6 3)         ; => 2
(/ 3 2)         ; => 1.5
(quotient 7 2)  ; => 3
```

To convert between integers and floats:

- [`inexact`](/reference/otium.core/#inexact) converts an integer to a float.
- [`exact`](/reference/otium.core/#exact) converts an integer-valued float (such
  as `3.0`) to an integer, and raises an error on a fractional float.
- [`floor`](/reference/otium.core/#floor),
  [`ceiling`](/reference/otium.core/#ceiling),
  [`round`](/reference/otium.core/#round), and
  [`truncate`](/reference/otium.core/#truncate) convert any float directly to an
  integer.

```otium
(inexact 3)      ; => 3.0
(exact 3.0)      ; => 3
(floor 3.7)      ; => 3
(ceiling 3.2)    ; => 4
(round 3.5)      ; => 4
(truncate -3.7)  ; => -3
```

Note the difference between `int?` and
[`integer?`](/reference/otium.core/#integer?): `int?` checks whether a value is
stored as an integer, while `integer?` follows Scheme and also returns `#t` for
whole-numbered floats.

```otium
(int? 3.0)      ; => #f
(integer? 3.0)  ; => #t
```

Integers have a fixed signed 63-bit range, from `-4611686018427387904` (`-2^62`)
to `4611686018427387903` (`2^62 - 1`). Arithmetic with `+`, `-`, and `*` wraps
silently past those bounds without raising an error:

```otium
(+ 4611686018427387903 1)  ; => -4611686018427387904
```

## Equality

Otium provides three equality predicates, each for a different comparison:

- [`=`](/reference/otium.core/#=) compares numbers by numeric value, including
  across integers and floats. It raises an error on non-numbers.
- [`equal?`](/reference/otium.core/#equal?) compares strings, lists, and arrays
  by their contents, and numbers of the same type by value. An integer and a
  float are never `equal?`, even when they are numerically `=`.
- [`eq?`](/reference/otium.core/#eq?) tests whether two expressions refer to the
  exact same object. Symbols, keywords, booleans, `nil`, `'()`, characters, and
  integers with the same value are `eq?`, while two separately allocated
  strings, lists, or arrays with the same contents are not.

```otium
(= 1 1.0)                         ; => #t
(equal? 1 1.0)                    ; => #f
(equal? "abc" (str "a" "bc"))     ; => #t
(equal? [1 2] [1 2])              ; => #t
(equal? '(1 2) (list 1 2))        ; => #t

(eq? :ok :ok)                     ; => #t
(eq? [1 2] [1 2])                 ; => #f
(def nums [1 2])
(eq? nums nums)                   ; => #t
```

Tables, records, and class instances are `equal?` only to themselves, even when
two of them hold the exact same keys or field values.

```otium
(equal? {:a 1} {:a 1})  ; => #f

(defrecord Point (x y))
(def p1 (make-point :x 1 :y 2))
(def p2 (make-point :x 1 :y 2))
(equal? p1 p2)          ; => #f
(equal? p1 p1)          ; => #t
```

To compare two records or class instances by content, compare their fields
directly or write a small predicate:

```otium
(def (point=? a b)
  (and (= (a :x) (b :x))
       (= (a :y) (b :y))))

(point=? p1 p2)  ; => #t
```

For tables, compare the keys and values you care about. In tests, when insertion
order matches, comparing their [`str`](/reference/otium.core/#str) output is a
quick alternative:

```otium
(def t1 {:a 1 :b 2})
(def t2 {:a 1 :b 2})
(and (equal? (t1 :a) (t2 :a)) (equal? (t1 :b) (t2 :b)))  ; => #t
(equal? (str t1) (str t2))                               ; => #t
```

<!-- generated from values.md.spec sha256:34f2b2b13a37272f7e9e49d6b3d98acf219b27d361fd40b86c6923e43dc477ea -->
