# ✨ Dates and times

"9:30" means different things depending on context. It can be when a shop opens
every morning, what a clock on a wall in Oslo shows on a given evening, or a
specific moment in time that has already passed. Mixing those up causes subtle
bugs, especially across time zones or when clocks change for summer time.

The [otium.date](/reference/otium.date/) library separates them into five types,
so each value says what it represents.

```otium
(require otium.date :as date)
```

## The five types

Imagine planning a night train from Oslo to Lisbon in March 2027, and a phone
call home once you arrive. Each piece of the trip fits one of the five types:

| Type | What it means | Trip example | How to make one |
| --- | --- | --- | --- |
| `Date` | A calendar day, no time or zone | The day the trip starts | `(date/of 2027 3 27)` |
| `Time` | A time of day, no date or zone | When the dining car opens | `(date/clock 7 30)` |
| `DateTime` | A date and time, without a zone | A printed timetable entry | `(date/of 2027 3 27 21 30)` |
| `Zoned` | A date and time in a time zone | The train leaving Oslo | `(date/in-zone timetable "Europe/Oslo")` |
| `Instant` | A single moment, the same everywhere | When you booked the ticket | `(date/from-seconds 1800000000)` |

[`of`](/reference/otium.date/#of) builds a `Date` from year, month, and day, or
a `DateTime` when you also pass an hour (and optional minutes, seconds, and
nanoseconds). [`clock`](/reference/otium.date/#clock) builds a `Time`,
[`in-zone`](/reference/otium.date/#in-zone) attaches a time zone to make a
`Zoned`, and [`from-seconds`](/reference/otium.date/#from-seconds) turns Unix
seconds into an `Instant`.

```otium
(def trip-day (date/of 2027 3 27))
(def breakfast (date/clock 7 30))
(def timetable (date/of 2027 3 27 21 30))
(def departure (date/in-zone timetable "Europe/Oslo"))
(def booked (date/from-seconds 1800000000))
```

For the current time, call [`now`](/reference/otium.date/#now) for a `Zoned` or
[`today`](/reference/otium.date/#today) for a `Date`. Both use the system's
local time zone unless you pass a zone name such as
`(date/now "Europe/Lisbon")`.

You can also move between types with [`at`](/reference/otium.date/#at)
(combining a `Date` and a `Time` into a `DateTime`),
[`to-instant`](/reference/otium.date/#to-instant),
[`to-date`](/reference/otium.date/#to-date),
[`to-time`](/reference/otium.date/#to-time), and
[`to-date-time`](/reference/otium.date/#to-date-time).

## Reading and changing parts

All five types are immutable records. Read a field by calling the value with a
keyword, just like any other Otium record:

```otium
(departure :month)      ;; => 3
(departure :hour)       ;; => 21
(date/weekday trip-day) ;; => :saturday
```

[`weekday`](/reference/otium.date/#weekday) returns a keyword from `:monday` to
`:sunday`.

Because values never change in place, [`change`](/reference/otium.date/#change)
returns a new value with the given fields replaced and leaves the original
untouched:

```otium
(def later (date/change departure {:hour 22 :minute 15}))
(date/text later)     ;; => "2027-03-27T22:15:00+01:00[Europe/Oslo]"
(date/text departure) ;; => "2027-03-27T21:30:00+01:00[Europe/Oslo]"
```

## Calculating and comparing

A span of time is a table of units, such as `{:days 4}` or
`{:hours 1 :minutes 30}`. Pass one to [`add`](/reference/otium.date/#add) or
[`subtract`](/reference/otium.date/#subtract). When you add months or years and
the target month has fewer days, `add` clamps to the last day of that month, so
one month after January 31 is February 28 (or February 29 in a leap year):

```otium
(date/text (date/add trip-day {:days 4}))              ;; => "2027-03-31"
(date/text (date/add (date/of 2027 1 31) {:months 1})) ;; => "2027-02-28"
```

[`until`](/reference/otium.date/#until) returns the span from one date or time
to another. [`next`](/reference/otium.date/#next) moves forward to a weekday,
and [`start-of`](/reference/otium.date/#start-of) snaps to the beginning of a
unit such as `:month`, `:week` (starting on Monday), or `:day`:

```otium
(date/until trip-day (date/of 2027 4 5))       ;; => {:days 9}
(date/text (date/next trip-day :friday))       ;; => "2027-04-02"
(date/text (date/start-of trip-day :month))    ;; => "2027-03-01"
```

In Otium, records are [`equal?`](/reference/otium.core/#equal?) only to
themselves, so two separately constructed dates for the same day are not
`equal?`. Compare dates and times with [`same?`](/reference/otium.date/#same?),
[`before?`](/reference/otium.date/#before?),
[`after?`](/reference/otium.date/#after?), or
[`compare`](/reference/otium.date/#compare):

```otium
(equal? (date/of 2027 3 27) (date/of 2027 3 27))     ;; => #f
(date/same? (date/of 2027 3 27) (date/of 2027 3 27)) ;; => #t
(date/before? trip-day (date/of 2027 4 5))           ;; => #t
```

## Time zones and clock changes

Calling `in-zone` on a `Zoned` or an `Instant` keeps the exact same moment and
shows what clocks read in the new zone. Suppose the journey to Lisbon takes 38
hours, and once there you schedule a call home for 20:00 Lisbon time:

```otium
(def arrival (date/in-zone (date/add departure {:hours 38}) "Europe/Lisbon"))
(date/text arrival) ;; => "2027-03-29T11:30:00+01:00[Europe/Lisbon]"

(def call-lisbon (date/in-zone (date/of 2027 3 29 20 0) "Europe/Lisbon"))
(def call-oslo (date/in-zone call-lisbon "Europe/Oslo"))
(date/text call-oslo)              ;; => "2027-03-29T21:00:00+02:00[Europe/Oslo]"
(date/same? call-lisbon call-oslo) ;; => #t
```

Calendar units (`:years`, `:months`, `:weeks`, `:days`) follow the wall clock,
while exact units (`:hours`, `:minutes`, `:seconds`, and fractions) count
elapsed time. The night the train leaves Oslo, March 28, 2027, Europe springs
forward from 02:00 to 03:00. Adding one day keeps the clock at 21:30 (23 real
hours later); adding 24 hours lands on 22:30:

```otium
(date/text (date/add departure {:days 1}))   ;; => "2027-03-28T21:30:00+02:00[Europe/Oslo]"
(date/text (date/add departure {:hours 24})) ;; => "2027-03-28T22:30:00+02:00[Europe/Oslo]"
```

When clocks spring forward, times inside the skipped hour never happen. When
clocks fall back (October 31, 2027 in Oslo, where 02:00 to 03:00 repeats), those
times happen twice. By default, `in-zone` uses `:compatible`: it pushes a
skipped time forward past the gap, and picks the earlier occurrence of a
repeated time. Pass `:earlier`, `:later`, or `:reject` as a third argument when
you want different behavior:

```otium
;; Skipped time: 02:30 on 2027-03-28 moves forward to 03:30 (+02:00)
(date/text (date/in-zone (date/of 2027 3 28 2 30) "Europe/Oslo"))
;; => "2027-03-28T03:30:00+02:00[Europe/Oslo]"

;; Repeated time: 02:30 on 2027-10-31 defaults to the first (+02:00)
(date/text (date/in-zone (date/of 2027 10 31 2 30) "Europe/Oslo"))
;; => "2027-10-31T02:30:00+02:00[Europe/Oslo]"

;; Ask for the second occurrence (+01:00)
(date/text (date/in-zone (date/of 2027 10 31 2 30) "Europe/Oslo" :later))
;; => "2027-10-31T02:30:00+01:00[Europe/Oslo]"
```

## Reading and writing

[`text`](/reference/otium.date/#text) formats any date, time, or span in ISO
8601 (with the `[Zone]` suffix from RFC 9557 for `Zoned`).
[`parse`](/reference/otium.date/#parse) reads those strings back and picks the
type from the string's shape:

```otium
(date/date? (date/parse "2027-03-27"))                             ;; => #t
(date/zoned? (date/parse "2027-03-27T21:30:00+01:00[Europe/Oslo]")) ;; => #t
(date/instant? (date/parse "2027-03-27T20:30:00Z"))                ;; => #t
```

For human-readable output or non-ISO input, pass a format pattern to
[`format`](/reference/otium.date/#format) or as a second argument to `parse`.
Putting `-` after `%`, as in `%-d`, strips leading zeros:

```otium
(date/format departure "%A, %-d %B %Y at %H:%M %Z")
;; => "Saturday, 27 March 2027 at 21:30 CET"

(date/text (date/parse "27/03/2027 21:30" "%d/%m/%Y %H:%M"))
;; => "2027-03-27T21:30:00"
```

[`relative`](/reference/otium.date/#relative) describes how far away a date or
time is in plain English, relative to the current time or a base value you
supply:

```otium
(date/relative (date/of 2027 3 30) trip-day)                 ;; => "in 3 days"
(date/relative (date/subtract departure {:hours 2}) departure) ;; => "2 hours ago"
```

See the [otium.date reference](/reference/otium.date/) for the full list of
pattern codes, including `:http` for HTTP header timestamps.

## Parsing spans and timeouts

[`parse-span`](/reference/otium.date/#parse-span) reads durations written by
people (like `"1h 30m"` or `"2 days, 4 hours"`) as well as ISO 8601 durations
(`"PT1H30M"`). [`describe-span`](/reference/otium.date/#describe-span) writes a
span in words, and [`span-seconds`](/reference/otium.date/#span-seconds)
converts one into a number of seconds for timeouts or sleeps:

```otium
(def layover (date/parse-span "1h 30m")) ;; => {:hours 1 :minutes 30}
(date/describe-span layover)             ;; => "1 hour, 30 minutes"
(date/span-seconds layover)              ;; => 5400
```

`span-seconds` raises an error if the span contains `:months` or `:years`,
because their lengths vary.

## Handling bad input

Invalid dates, unknown time zones, and text that does not match the expected
format raise a `date-error` condition. Catch it with
[`date/error?`](/reference/otium.date/#error?):

```otium
(try
  (date/parse "2027-02-30")
  (catch (date/error? err)
    (condition-message err)))
;; => "day has to be from 1 to 28: 30"
```

See [Errors and recovery](../guide/errors.md) for more on `try`, conditions, and
[`condition-message`](/reference/otium.core/#condition-message).

## What to store

What you save to a file or database depends on whether the time is in the past
or the future:

- For something that already happened (a log entry, a booking timestamp, a file
  modification time), store an `Instant` (with `date/text`, ending in `Z`, or as
  Unix seconds with [`to-seconds`](/reference/otium.date/#to-seconds)). That
  moment is fixed and never changes.
- For something planned in the future (a train departure, a recurring call),
  store the local `DateTime` together with the time zone name, such as
  `"Europe/Oslo"`, rather than converting to an `Instant` up front. Governments
  change summer time rules and offsets; keeping the wall time and zone name lets
  `in-zone` apply the current rules when the date arrives.

Other Otium functions return Unix seconds as numbers, such as
[`current-second`](/reference/otium.core/#current-second) and the `:modified`
field from [`file-info`](/reference/otium.core/#file-info). Pass them to
`from-seconds` to turn them into `Instant` values:

```otium
(date/from-seconds (current-second))
(date/from-seconds ((file-info "example.ot") :modified))
```

<!-- generated from dates.md.spec sha256:ee1710071a9b8b1c5c48c745620731b2887e63c744c3e2898a45802d05da6d30 -->
