# ✨ Pattern matching

Checking structured data with [`cond`](/reference/otium.core/#cond) and
[`get`](/reference/otium.core/#get) mixes two jobs: verifying that a value has
the shape you expect and pulling its parts into local names.
[`match`](/reference/otium.core/#match) does both in one step.

Suppose a harbour master receives messages represented as tables with a `:kind`
key: ships arriving, ships departing, and storm warnings. Written with `cond`
and `get`, a small dispatcher repeats the same table checks and lookups in every
branch:

```otium
(def (describe-message msg)
  (cond
    ((and (table? msg) (eq? (get msg :kind) :arrive) (get msg :ship))
     (str (get msg :ship) " arriving"))
    ((and (table? msg) (eq? (get msg :kind) :depart) (get msg :ship))
     (str (get msg :ship) " departing"))
    ((and (table? msg) (eq? (get msg :kind) :storm) (get msg :wind))
     (str "storm warning: " (get msg :wind) " knots"))
    (else "unknown message")))
```

With `match`, each branch describes the shape it expects and names the fields it
needs:

```otium
(def (describe-message msg)
  (match msg
    ({:kind :arrive :ship ship} (str ship " arriving"))
    ({:kind :depart :ship ship} (str ship " departing"))
    ({:kind :storm :wind wind} (str "storm warning: " wind " knots"))
    (_ "unknown message")))

(describe-message {:kind :arrive :ship "North Star" :berth 4})
;; => "North Star arriving"
```

`match` evaluates its input once, then tries each clause from top to bottom.
Read a clause as a pattern followed by one or more body expressions to run when
that pattern fits. The first clause that fits runs with any names from its
pattern bound, and `match` ignores the remaining clauses.

## Matching a single value

The simplest patterns match one value at a time:

- A name such as `ship` or `wind` matches any value and binds that name for the
  clause body.
- `_` matches any value and discards it without binding anything.
- Constants match themselves: numbers, strings, keywords, booleans (`#t` and
  `#f`), characters, `nil`, and `'()`. Numbers must match in both value and
  type, so `4` does not match `4.0`.
- Quoted symbols such as `'unknown` match that exact symbol.

A bare name in a pattern always creates a new local binding; it never compares
against an existing variable of the same name. If you have
`(def flagship "North Star")` and write `(flagship :flagship)`, that clause
binds a fresh `flagship` to whatever value arrived and matches every input. To
compare against an existing variable or expression, wrap it in `(== expr)`,
which checks equality with [`equal?`](/reference/otium.core/#equal?):

```otium
(def flagship "North Star")

(def (check-ship ship)
  (match ship
    ((== flagship) :flagship)
    ("Sea Lark" :ferry)
    ('unknown :unidentified)
    (nil :none)
    (_ :visitor)))

(check-ship "North Star") ;; => :flagship
(check-ship "Osprey")     ;; => :visitor
(check-ship 'unknown)     ;; => :unidentified
```

## Matching tables

A table pattern `{:key pattern ...}` matches only a table where every listed key
is present and its value fits the corresponding sub-pattern. In Otium tables,
missing keys return `nil` and storing `nil` deletes a key, so a key must be
present with a non-`nil` value to match.

Extra keys in the table are fine and are ignored. A pattern can also sit inside
another pattern, so you can unpack nested tables in a single clause:

```otium
(def (berth-note msg)
  (match msg
    ({:kind :arrive :ship ship :berth berth}
     (str ship " -> berth " berth))
    ({:kind :storm :source {:station name} :wind wind}
     (str name " reports " wind " knots"))
    (_ "ignored")))

(berth-note {:kind :arrive :ship "North Star" :berth 4 :draft 6})
;; => "North Star -> berth 4"
(berth-note {:kind :storm :source {:station "Point Reyes" :sector :west} :wind 48})
;; => "Point Reyes reports 48 knots"
```

The first call has an extra `:draft` key and the second has an extra `:sector`
key inside `:source`. Both still match.

## Matching lists and arrays

List patterns use `(list p ...)` and match only lists of that exact length,
never arrays. Put `& rest` (or dotted `. rest`) at the end to bind the remaining
tail list, which is `'()` when there are no extra elements:

```otium
(def (next-waiting queue)
  (match queue
    ((list) :empty)
    ((list only) (str "last ship: " only))
    ((list first & rest) (str first " next, " (length rest) " behind"))))

(next-waiting '())
;; => :empty
(next-waiting '("North Star" "Sea Lark" "Osprey"))
;; => "North Star next, 2 behind"
```

Array patterns use `[p ...]` and match only arrays of that exact length, never
lists. Unlike list patterns, an array pattern cannot bind the rest of the array.
You can only ignore trailing elements with `& _`, which checks that the array
has at least the listed elements; writing `[x & rest]` is a syntax error.

```otium
(def (sector-position pos)
  (match pos
    ([x y] (str "grid " x "," y))
    ([x y & _] (str "grid " x "," y " (extra readings ignored)"))
    (_ "bad position")))

(sector-position [12 7])    ;; => "grid 12,7"
(sector-position [12 7 45]) ;; => "grid 12,7 (extra readings ignored)"
```

## Guards and alternatives

When a shape check is not enough on its own, add a `:when` guard right after the
pattern: `(pattern :when test body ...)`. The guard expression sees all names
bound by the pattern. If the guard evaluates to `nil` or `#f`, the clause fails
and `match` moves on to the next clause.

To accept any of several patterns in one branch, group them with
`(or p1 p2 ...)`. If the alternatives bind names, every alternative must bind
the same set of names.

```otium
(def (alert-level msg)
  (match msg
    ({:kind :storm :wind wind} :when (>= wind 50) :close-harbour)
    ({:kind :storm :wind wind} :when (>= wind 30) :small-craft-warning)
    ({:kind (or :arrive :depart) :ship ship} (str "traffic: " ship))
    (_ :normal)))

(alert-level {:kind :storm :wind 55})          ;; => :close-harbour
(alert-level {:kind :storm :wind 35})          ;; => :small-craft-warning
(alert-level {:kind :storm :wind 18})          ;; => :normal
(alert-level {:kind :depart :ship "Sea Lark"}) ;; => "traffic: Sea Lark"
```

With `:wind 18`, both storm guards return `#f`, so `match` falls through to the
`_` clause.

## When no clause matches

If no clause fits the value, `match` raises a
[`match-error`](/reference/otium.core/#match-error) condition with the unmatched
value stored under `:value` (see [Errors and recovery](errors.md)).

Add a trailing `_` clause at the edges of your program, where unknown input is
expected: parsing messages from a socket, reading user input, or filtering a log
stream that may contain kinds you do not care about.

Leave `_` out inside your own code when every valid value must be one of a known
set of shapes:

```otium
(def (berth-change msg)
  (match msg
    ({:kind :arrive :berth berth} (list :occupy berth))
    ({:kind :depart :berth berth} (list :free berth))))

(berth-change {:kind :arrive :berth 4}) ;; => (:occupy 4)
```

If another part of the program passes `{:kind :arive :berth 4}` or a new `:kind`
you forgot to handle, letting `match` fail surfaces the bug immediately with the
bad message attached, instead of silently returning a fallback value.

## Putting it together

This router combines table patterns, `==`, nested lists and arrays, `or`,
`:when`, and a catch-all clause for external harbour traffic:

```otium
(def (route-message msg)
  (match msg
    ({:kind :storm :wind wind :pos [x y & _]} :when (>= wind 50)
     (str "CLOSE HARBOUR: " wind " kt at " x "," y))
    ({:kind :storm :level (or :gale :squall) :wind wind}
     (str "advisory: " wind " kt"))
    ({:kind :arrive :ship (== flagship) :berth berth}
     (str "priority berth " berth " for " flagship))
    ({:kind :arrive :ship ship :cargo (list first & rest)}
     (str ship " arriving with " first " (+" (length rest) " more)"))
    ({:kind :depart :ship ship :berth berth}
     (str ship " cleared from berth " berth))
    (_ "unrecognized message")))

(route-message {:kind :storm :wind 58 :pos [12 7 3]})
;; => "CLOSE HARBOUR: 58 kt at 12,7"
(route-message {:kind :storm :level :gale :wind 38})
;; => "advisory: 38 kt"
(route-message {:kind :arrive :ship "North Star" :berth 1})
;; => "priority berth 1 for North Star"
(route-message {:kind :arrive :ship "Osprey" :cargo '("timber" "salt" "coal")})
;; => "Osprey arriving with timber (+2 more)"
(route-message {:kind :depart :ship "Sea Lark" :berth 2})
;; => "Sea Lark cleared from berth 2"
(route-message {:kind :ping})
;; => "unrecognized message"
```

Actor mailboxes use these same patterns:
[`receive`](/reference/otium.thread/#receive) matches incoming messages with
`match` clauses. See [Concurrency](concurrency.md) for how actors send and
receive messages.

<!-- generated from matching.md.spec sha256:ccf4cdfe4761abbfb1b19f6d9da7d802e9a5ec152c30813f07a8c43bb454582b -->
