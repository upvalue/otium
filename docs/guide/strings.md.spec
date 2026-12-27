---
title: "Strings, symbols and keywords"
prompt: |
  Write a guide to working with text and names in Otium, for a programmer who
  knows some Lisp and is learning Otium. They should come away able to build,
  search and take apart strings, and know when to use a symbol, a keyword or a
  string. Point out that, unlike in Scheme, strings can't be changed in place.
---

## Theme

The examples handle postcards: an address to split up, a greeting to put
together, a table describing one card. Use the same names through the page.

## Cover

Open with the choice: strings are for text that people read or that comes from
outside, keywords are for tags and table keys, and symbols are for names in
code. Characters are what a string is made of.

Then, in order:

1. Building strings: `str` to join values of any kind, `string-join` for a
   list or array of strings, with the separator first.
2. Searching and taking apart: length, a character by position, `substring`,
   splitting, trimming, replacing, and testing for a prefix or a part. Show the
   few that a program uses most, working on one address. Don't list them all.
3. Walking the characters of a string with `for`, with a link to
   [Loops](loops.md).
4. Long strings built a piece at a time: use a buffer.
5. Turning text into numbers and back, and what comes back when the text isn't
   a number. Show how to print a value as code with `write` and as text with
   `display` in one pair of examples. Link to [Files and I/O](io.md).
6. Keywords and symbols: what each looks like, why keywords suit table keys,
   and where symbols turn up. Then converting between them and strings.

There is no library for formatting output with templates or padding.
`otium.format` formats source code, so leave it out.
