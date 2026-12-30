---
title: "Dates and times"
prompt: |
  Write a guide to dates and times in Otium with `otium.date`, for a programmer who knows
  some Lisp and is learning Otium. They should come away knowing which of the types to use
  for what, able to calculate with dates, read and write them, and handle time zones
  without being caught out when clocks change.
---

## Theme

The examples plan a trip by night train from Oslo to Lisbon and a call home from there. Use
fixed dates in 2027 so that results are the same for every reader, except where the
example is about the time now.

## Cover

Open with the problem: "9:30" can mean a time that a shop opens every day, a moment that
has passed, or what a clock shows somewhere, and mixing these up is where bugs come from.
So there is a type for each.

Then, in order:

1. The five types, each with a use from the trip and how to make one. Which to use: this is
   the heart of the page. A short list or table is fine here.
2. Reading the parts, such as the month or the weekday, and changing one. Values never
   change; functions return new ones.
3. Calculating: adding a span, how far apart two are, the next Friday, the start of a month.
   Say what a month after January 31 is. Compare with the library's functions, because
   `equal?` is false for two dates that are the same.
4. Time zones: when a train arrives, in the time of another place. The difference between a
   day later and 24 hours later on the night the clocks change, in one example. A time that
   doesn't exist or happens twice, and what you get by default.
5. Reading and writing: the standard form with `text` and `parse`, patterns for people, and
   relative times such as "in 3 days".
6. Spans that people type, such as "1h 30m", and turning one into seconds for a timeout.
7. Text that isn't a date: catch the error. Link to [Errors and
   recovery](../guide/errors.md).

End with what to store: an instant for something that happened, and a date and time with the
name of its zone for something planned. Say why. Mention `current-second` and `file-info`
as places where seconds come from, with `from-seconds`.
