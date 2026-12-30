---
title: "SQLite"
prompt: |
  Write a guide to using a SQLite database with `ext.sqlite`, for a programmer who
  knows some Lisp and some SQL and is learning Otium. They should come away able to
  open a database, build queries out of parts, keep values apart from SQL, and make
  several changes that succeed or fail together.
---

## Theme

The examples run a tool library, where neighbours borrow drills and ladders. It has
a table of tools and a table of loans. Use an in-memory database, so that every
example can be typed in order, and say how to use a file instead.

## Cover

Open with the idea: queries are Otium values made with forms that look like SQL, so
a program can add a condition to one without gluing strings together, and values
always travel apart from the SQL.

Then, in order:

1. Open a database and close it with `with`. Create the tables with `sql/raw`. After
   that the examples can use a connection that stays open.
2. Add rows with `insert-into`, and get the new id with `returning`.
3. Read rows with `select`. Rows are arrays of values in the order of the columns.
   Columns and tables are keywords; anything else in a query is a value. Show a
   condition, an order and a limit.
4. Build a query up with `compose`: start from one query and add conditions only when
   they are asked for. This is the best reason to use the library, so give it room.
   A `nil` clause is skipped, and conditions add up with AND. Show how to look at the
   SQL with `inspect`.
5. Join the two tables, and count in groups.
6. SQL the forms don't cover, such as an update or a delete, with `sql/raw` and `?`
   for each value. Warn that its text is trusted: never put input into it.
7. Transactions in `with`: they commit at the end and roll back on an error.
   Show both.
8. How values are stored: `nil` is NULL, and booleans come back as 1 and 0.
9. When a statement fails: catch the error by its type, as in a unique name used
   twice. Link to [Errors and recovery](../guide/errors.md).

Mention prepared statements in a sentence or two, for a large number of inserts or
results too large to hold at once. Say that a query stops every thread until SQLite
answers. Say that SQLite has to be installed.
