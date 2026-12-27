# ✨ Strings, symbols and keywords

Otium has three kinds of text-like values, each for a different job. Strings
hold text that people read or that arrives from files, users and the network.
Keywords are self-evaluating tags and table keys, like `:city` or `:airmail`.
Symbols are names in code, like the names of functions, namespaces and condition
types.

A string is a sequence of Unicode characters. Character literals start with
`#\`, such as `#\M`, `#\space` and `#\newline`. Unlike in Scheme, strings in
Otium are immutable: you cannot change a character in place, and every string
operation returns a new string. Compare strings by their contents with
[`equal?`](/reference/otium.core/#equal?).

Here is a table describing one postcard, using keywords for keys and tags and
strings for the text on the card:

```otium
(def card {:to "Maya Lin"
           :city "Kyoto"
           :stamp 85
           :kind :airmail})
```

## Building strings

Use [`str`](/reference/otium.core/#str) to join values of any kind into one
string, with no separator between them. Numbers, characters, keywords and other
values are converted using their display form:

```otium
(str "Greetings from " (card :city) ", " (card :to) "! Postage: " (card :stamp) " yen.")
;; => "Greetings from Kyoto, Maya Lin! Postage: 85 yen."
```

When you already have a list or array of strings and want a separator between
them, use [`string-join`](/reference/otium.core/#string-join). The separator
comes first:

```otium
(def lines ["Maya Lin" "14 Cedar Lane" "Kyoto 604-8006"])

(string-join ", " lines)
;; => "Maya Lin, 14 Cedar Lane, Kyoto 604-8006"

(string-join "\n" lines)
;; => "Maya Lin\n14 Cedar Lane\nKyoto 604-8006"
```

## Searching and taking apart strings

String indexes are zero-based character positions, counting Unicode code points
rather than bytes. Most text work uses a handful of functions from
[otium.core](/reference/otium.core/):

- [`string-trim`](/reference/otium.core/#string-trim) removes leading and
  trailing ASCII whitespace.
- [`string-length`](/reference/otium.core/#string-length) (or
  [`length`](/reference/otium.core/#length)) counts characters.
- [`string-ref`](/reference/otium.core/#string-ref) and
  [`get`](/reference/otium.core/#get) return the character at an index.
  Out-of-range indexes raise an error in `string-ref`, while `get` returns
  `nil`.
- [`substring`](/reference/otium.core/#substring) takes a start index
  (inclusive) and an optional end index (exclusive).
- [`string-split`](/reference/otium.core/#string-split) splits on a literal
  separator into an array, or on runs of whitespace if you omit the separator.
- [`string-replace`](/reference/otium.core/#string-replace) replaces every
  literal occurrence of one string with another.
- [`string-starts-with?`](/reference/otium.core/#string-starts-with?) and
  [`string-contains?`](/reference/otium.core/#string-contains?) test for a
  prefix or a substring.

Working on one raw postcard address:

```otium
(def address "  Maya Lin, 14 Cedar Ln, Kyoto 604-8006  ")
(def clean (string-trim address))
;; => "Maya Lin, 14 Cedar Ln, Kyoto 604-8006"

(string-length clean)              ;; => 37
(string-ref clean 0)               ;; => #\M
(get clean 99)                     ;; => nil
(substring clean 0 8)              ;; => "Maya Lin"
(string-split clean ", ")          ;; => ["Maya Lin" "14 Cedar Ln" "Kyoto 604-8006"]
(string-replace clean "Ln" "Lane") ;; => "Maya Lin, 14 Cedar Lane, Kyoto 604-8006"
(string-starts-with? clean "Maya") ;; => #t
(string-contains? clean "Kyoto")   ;; => #t
```

See [otium.core](/reference/otium.core/) for the remaining string and character
functions, including case conversion, ordering comparisons and
`string-ends-with?`.

## Walking characters

Functions like `map` and `filter` work on lists and arrays, not strings. To walk
the characters of a string, use [`for`](/reference/otium.core/#for) with an
`:in` driver. Each pass binds the next character:

```otium
(for ((c :in clean)
      (digits :sum 1 :when (char-numeric? c)))
  => digits)
;; => 9
```

Here [`char-numeric?`](/reference/otium.core/#char-numeric?) tests each
character for an ASCII digit, and the loop counts how many appear in `clean`.
See [Loops](loops.md) for the rest of `for`.

## Building long strings with a buffer

Because strings are immutable, joining pieces with `str` inside a loop copies
everything built so far on each step. When you assemble a longer string a piece
at a time, use a mutable [`buffer`](/reference/otium.core/#buffer). Append
values with [`buffer-push!`](/reference/otium.core/#buffer-push!), which accepts
any number of arguments in display form, and turn the result into a string with
[`buffer->string`](/reference/otium.core/#buffer->string):

```otium
(def (format-label lines)
  (let ((out (buffer)))
    (for ((line :in lines))
      (buffer-push! out "  " line "\n"))
    (buffer->string out)))

(format-label lines)
;; => "  Maya Lin\n  14 Cedar Lane\n  Kyoto 604-8006\n"
```

## Numbers and printing

[`string->number`](/reference/otium.core/#string->number) parses an integer or
float from a string, ignoring surrounding whitespace. When the text is not a
valid number, it returns `nil` (unlike Scheme, which returns `#f`).
[`number->string`](/reference/otium.core/#number->string) converts a number back
to text:

```otium
(string->number "85")       ;; => 85
(string->number " 12.50 ")  ;; => 12.5
(string->number "604-8006") ;; => nil
(number->string (card :stamp)) ;; => "85"
```

When printing values, [`write`](/reference/otium.core/#write) outputs readable
Otium syntax (strings keep their quotes and escapes), while
[`display`](/reference/otium.core/#display) outputs text for people to read:

```otium
(write "Wish you were here" :airmail)
(newline)
;; prints: "Wish you were here" :airmail

(display "Wish you were here" :airmail)
(newline)
;; prints: Wish you were here :airmail
```

Both separate multiple arguments with spaces and do not add a trailing newline;
call [`newline`](/reference/otium.core/#newline) or use `println` when you want
one. For writing to files and string ports, see [Files and I/O](io.md).

## Keywords and symbols

A keyword starts with a colon, like `:airmail`, and evaluates to itself. A
symbol has no colon and names a binding when evaluated, so you quote it as
`'airmail` when you want the symbol itself as data.

Keywords fit table keys and option tags well for three reasons. They need no
quoting, they are interned so [`eq?`](/reference/otium.core/#eq?) compares them
by identity, and a keyword can be called as a function to look itself up in a
table:

```otium
(:city card)                   ;; => "Kyoto"
(eq? :airmail (card :kind))    ;; => #t
```

Symbols turn up wherever code is represented as data: variable and function
names, namespace names, macro inputs and outputs, and condition `:type` values
such as `'io-error`. Like keywords, symbols are interned, so two symbols with
the same name are `eq?`.

To convert between strings, symbols and keywords,
[`name`](/reference/otium.core/#name) returns the text without any leading
colon, [`keyword`](/reference/otium.core/#keyword) interns a keyword from any of
the three, and [`symbol`](/reference/otium.core/#symbol) interns a symbol from
any of the three:

```otium
(name :airmail)      ;; => "airmail"
(name 'airmail)      ;; => "airmail"
(keyword "airmail")  ;; => :airmail
(keyword 'airmail)   ;; => :airmail
(symbol :airmail)    ;; => airmail
```

When you want to require one specific input type,
[`keyword->string`](/reference/otium.core/#keyword->string),
[`symbol->string`](/reference/otium.core/#symbol->string) and
[`string->symbol`](/reference/otium.core/#string->symbol) check their argument
and raise an error on anything else.

<!-- generated from strings.md.spec sha256:1ddb22b3a8b45bcd821042408f6471f90db4d6bdfab9293478f6fbe34aa897e4 -->
