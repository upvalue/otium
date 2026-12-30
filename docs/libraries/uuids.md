# ✨ Random numbers and UUIDs

Two common problems show up together in almost any program: picking something
nobody can predict, and naming something without asking a central counter for
the next number. Otium solves the second problem with the first.
[otium.random](/reference/otium.random/) draws random numbers and bytes from
the operating system, and [otium.uuid](/reference/otium.uuid/) builds unique
identifiers out of them.

The examples below run a village raffle: tickets are sold, winners are drawn,
and each ticket and prize gets its own identifier. Because the numbers come from
the operating system, results differ on every run; every output shown in
comments is an example from one run.

## Random numbers

Require `otium.random` to draw integers and floats:

```otium
(require otium.random :as random)

(random/integer 100)      ; example: 14 (0 to 99)
(random/integer 1 51)     ; example: 41 (1 to 50)
(random/float)            ; example: 0.7513059949802068
```

With one argument, [`integer`](/reference/otium.random/#integer) returns a whole
number from `0` up to the limit. With two arguments, it starts at the first
number and stops before the second. The end of the range is left out, just as in
[`range`](/reference/otium.core/#range), so `(random/integer 1 51)` picks a
raffle number from `1` through `50`.

[`float`](/reference/otium.random/#float) returns a floating-point number from
`0.0` up to, and not including, `1.0`.

## Choosing and shuffling

When you already have a list or array of candidates,
[`choose`](/reference/otium.random/#choose) picks one element at random and
[`shuffle`](/reference/otium.random/#shuffle) returns a copy in random order:

```otium
(def prizes ["jam jar" "wool scarf" "apple pie" "honey pot" "tea tin"])
(def tickets ["Ada" "Ben" "Cora" "Dan" "Eli"])

(random/choose prizes)    ; example: "honey pot"

(random/shuffle tickets)  ; example: ["Eli" "Ben" "Dan" "Cora" "Ada"]
tickets                   ; => ["Ada" "Ben" "Cora" "Dan" "Eli"]
```

Shuffling never mutates its input, so `tickets` keeps its original order. To
draw three distinct winners from the raffle, shuffle the tickets and
[`take`](/reference/otium.core/#take) the first three:

```otium
(take 3 (random/shuffle tickets))
; example: ["Eli" "Ben" "Ada"]
```

## Where the numbers come from

Every function in `otium.random` asks the operating system for entropy. The
results are unpredictable enough for passwords, session tokens, and secret claim
links. For those, ask for raw bytes with
[`bytes`](/reference/otium.random/#bytes):

```otium
(def claim-secret (random/bytes 16))
; example: #u8(126 168 73 40 140 216 232 74 246 244 30 9 84 17 65 254)
```

Because the numbers come from the operating system, there is no seed and you
cannot replay a run. When you need deterministic behavior in a test, pass the
choosing function into the code under test and default to `random/choose`:

```otium
(def (pick-door-prize items &optional (choose random/choose))
  (choose items))

(pick-door-prize prizes)                        ; example: "apple pie"
(pick-door-prize prizes (fn (xs) (xs 0)))       ; => "jam jar"
```

## UUIDs

When two stalls sell raffle tickets at the same time, they cannot both ask a
single counter for the next ticket number without coordinating. A UUID lets each
stall invent a name on its own without colliding.

In `otium.uuid`, a UUID is a 36-character lower-case string, so
[`equal?`](/reference/otium.core/#equal?) compares two UUIDs by value and you
can use them directly as table keys.

The library offers two kinds of UUID:

```otium
(require otium.uuid :as uuid)

(uuid/v7)  ; example: "01a2c84a-6eb5-739c-baaa-dc68611b2b55"
(uuid/v4)  ; example: "139f1c90-4299-478f-bcf9-3476fcea190b"
```

Pick between them based on what you want from the ID:

- [`v7`](/reference/otium.uuid/#v7) starts with the current time and fills the
  rest with random data. IDs made in order sort in that same order, which helps
  databases and logs. Use `v7` by default.
- [`v4`](/reference/otium.uuid/#v4) is random throughout. Use it when you do not
  want the ID to reveal when something was created.

A `v7` UUID, tagged or not, shows when it was made and is not a secret. Knowing
a `v7` should never by itself grant access to a record or let someone claim a
prize; use `random/bytes` for secrets.

When a UUID arrives from another system, it might use upper-case hex letters.
Pass it through [`parse`](/reference/otium.uuid/#parse) to check it and put it
into the lower-case form this library uses:

```otium
(uuid/parse "01890A5D-AC96-774B-BCCE-B302099A8057")
; => "01890a5d-ac96-774b-bcce-b302099a8057"
```

## Tagged UUIDs

A plain UUID says nothing about what it names. If a log line prints
`"01a2c84a-6eb5-739c-baaa-dc68611b2b55"`, you cannot tell whether it is a raffle
ticket or a prize.

[`tagged`](/reference/otium.uuid/#tagged) wraps a UUID in a shorter string with
a prefix that names the kind of thing it identifies. Tagged UUIDs follow the
TypeID format, so other languages with TypeID libraries can read and write them
too.

```otium
(def ticket-id (uuid/tagged "ticket"))
(def prize-id (uuid/tagged "prize"))

ticket-id  ; example: "ticket_01mb44mvnpfch88e2hjjqwps83"
prize-id   ; example: "prize_01mb44mvnpfygs0854qpsd1gj6"
```

By default, `uuid/tagged` creates a new `v7` UUID, so IDs with the same tag sort
in creation order.

The tag helps in two ways. A person reading a log or a table can tell a ticket
from a prize at a glance, and a function can check its arguments with
[`tagged?`](/reference/otium.uuid/#tagged?) and refuse the wrong kind:

```otium
(def (award! ledger ticket prize)
  (unless (uuid/tagged? ticket "ticket")
    (error (str "expected a ticket ID, got " ticket)))
  (unless (uuid/tagged? prize "prize")
    (error (str "expected a prize ID, got " prize)))
  (put! ledger ticket prize))

(def ledger {})
(award! ledger ticket-id prize-id)
; example: {"ticket_01mb44mvnpfch88e2hjjqwps83" "prize_01mb44mvnpfygs0854qpsd1gj6"}
```

Passing `prize-id` and `ticket-id` in the wrong order fails immediately instead
of silently recording bad data.

## Converting between tagged and plain UUIDs

A database column often expects a standard 36-character UUID.
[`untag`](/reference/otium.uuid/#untag) extracts the plain UUID for storage, and
`uuid/tagged` takes a second argument to put the tag back when you read the row
out:

```otium
(def stored (uuid/untag ticket-id))
; example: "01a2c84a-6eb6-7b22-8438-5194afcb6503"

(def restored (uuid/tagged "ticket" stored))
; example: "ticket_01mb44mvnpfch88e2hjjqwps83"

(equal? ticket-id restored)  ; => #t
```

## Handling invalid text

Text from a form, a file, or a command-line argument might not be a valid UUID.
You can test it first with [`uuid?`](/reference/otium.uuid/#uuid?) or
`uuid/tagged?`, which return `#t` or `#f` without raising an error:

```otium
(uuid/uuid? "ticket-42")                 ; => #f
(uuid/tagged? "not-a-uuid" "ticket")     ; => #f
```

You can also call `uuid/parse` or `uuid/untag` directly inside `try` and catch
[`uuid/error?`](/reference/otium.uuid/#error?):

```otium
(def (read-ticket-id text)
  (try (uuid/untag text)
       (catch (uuid/error? problem)
         (str "bad ID: " (condition-message problem)))))

(read-ticket-id "not-a-uuid")
; => "bad ID: not a tagged UUID: not-a-uuid"
```

See [Errors and recovery](../guide/errors.md) for more on `try` and conditions.

## Which to reach for

- Use `random/integer`, `random/float`, `random/choose`, or `random/shuffle`
  when you need a random draw or order.
- Use `random/bytes` for passwords, tokens, and secret links.
- Use `uuid/tagged` for identifiers in application code, logs, and APIs where
  mixing up two kinds of ID would cause bugs.
- Use `uuid/v7` when you need a plain UUID that sorts by creation time.
- Use `uuid/v4` when you need a plain UUID that does not expose when it was
  made.

Both `otium.random` and `otium.uuid` are available in the desktop builds, and
are not included in the browser and embedded builds.

<!-- generated from uuids.md.spec sha256:f679b216ec53654580944419f7c02fcd94c09280c70320b2280f84ae031c5783 -->
