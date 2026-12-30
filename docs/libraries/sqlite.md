# ✨ SQLite

Building SQL by concatenating strings breaks as soon as a search form has
optional filters or a user types an apostrophe. The
[ext.sqlite](/reference/ext.sqlite/) library represents queries as Otium values built from forms that look like SQL. Because
a query is a value, a function can take one and attach extra clauses to it
without manipulating strings. Every runtime value travels as a separate SQLite
parameter, never interpolated into the SQL text.

Because `ext.sqlite` calls the system's SQLite C library (`libsqlite3`), SQLite
must be installed on your machine before you can open a database.

The examples below run a small tool library where neighbours borrow drills and
ladders. They use an in-memory database so you can run them in order without
leaving files on disk.

## Opening a database and creating tables

Require `ext.sqlite` and pass a path to `sql/open`. The special path
`":memory:"` creates a temporary database in memory; pass a file path like
`"tools.db"` to store data on disk (SQLite creates the file if it does not
exist).

Wrap the connection in [`with`](/reference/otium.core/#with) so Otium closes it
when the body finishes or raises an error. Create tables with `sql/raw`, which
wraps a SQL statement string for `sql/execute!`.

```otium
(require ext.sqlite :as sql)

(with ((db (sql/open ":memory:")))
  (sql/execute! db
    (sql/raw "create table tools (id integer primary key, name text unique not null)"))
  (sql/execute! db (sql/select [(count :*)] (from :tools))))
;; => [[0]]
```

In a real program, keep the connection inside `with`. For the rest of this
guide, open one connection and leave it open so later examples can reuse the
same tables:

```otium
(def db (sql/open ":memory:"))

(sql/execute! db
  (sql/raw "create table tools (
              id integer primary key,
              name text unique not null,
              category text not null,
              available integer not null default 1,
              notes text)"))

(sql/execute! db
  (sql/raw "create table loans (
              id integer primary key,
              tool_id integer not null references tools(id),
              borrower text not null,
              returned integer not null default 0)"))
```

When you are finished with a standalone connection, close it with
`(close db nil)`.

## Adding rows

Use `sql/insert-into` with a table keyword, an array of column keywords, and an
array of values. Add a `(returning [...])` clause to get columns from the
inserted row, such as its generated primary key:

```otium
(sql/execute! db
  (sql/insert-into :tools [:name :category :available :notes]
                   ["Cordless drill" "power" #t "Includes charger"]
                   (returning [:id])))
;; => [[1]]

(sql/execute! db
  (sql/insert-into :tools [:name :category :available :notes]
                   ["Step ladder" "ladder" #t nil]
                   (returning [:id :name])))
;; => [[2 "Step ladder"]]
```

Add a few more tools for the queries ahead:

```otium
(sql/execute! db
  (sql/insert-into :tools [:name :category :available]
                   ["Extension ladder" "ladder" #f]))
(sql/execute! db
  (sql/insert-into :tools [:name :category :available]
                   ["Jigsaw" "power" #t]))
(sql/execute! db
  (sql/insert-into :tools [:name :category :available]
                   ["Pipe wrench" "hand" #t]))
```

## Reading rows

`sql/select` takes an array of columns followed by clauses such as `from`,
`where`, `order-by`, and `limit`. `sql/execute!` returns an array of rows, where
each row is an array of values in the same order as the selected columns.

Inside a query, keywords name tables and columns. Anything else, whether a
literal or a variable, is bound as a parameter value.

```otium
(sql/execute! db
  (sql/select [:id :name :category]
              (from :tools)
              (where (= :available #t))
              (order-by :name)
              (limit 3)))
;; => [[1 "Cordless drill" "power"] [4 "Jigsaw" "power"] [5 "Pipe wrench" "hand"]]
```

## Composing queries

Queries are immutable values, so you can define a base query once and derive
more specific queries from it with `sql/compose`. Each call returns a new query
and leaves the original untouched.

This pays off when a search function accepts optional filters. Wrap a
conditional clause in `sql/clause`: if the condition is false and evaluates to
`nil`, `sql/compose` skips it. When more than one `where` clause is present,
`sql/compose` combines them with `AND`.

```otium
(def all-tools
  (sql/select [:id :name :category :available]
              (from :tools)))

(def (find-tools category available-only)
  (sql/compose all-tools
    (when category (sql/clause (where (= :category category))))
    (when available-only (sql/clause (where (= :available #t))))
    (order-by :name)))
```

Use `sql/inspect` to see the generated SQL and parameter array before running a
query. Identifiers are quoted automatically and every runtime value becomes a
`?` placeholder:

```otium
(sql/inspect (find-tools "ladder" #f))
;; => {:sql "SELECT \"id\", \"name\", \"category\", \"available\" FROM \"tools\" WHERE (\"category\" = ?) ORDER BY \"name\"" :parameters ["ladder"]}

(sql/inspect (find-tools "ladder" #t))
;; => {:sql "SELECT \"id\", \"name\", \"category\", \"available\" FROM \"tools\" WHERE (\"category\" = ?) AND (\"available\" = ?) ORDER BY \"name\"" :parameters ["ladder" #t]}
```

Running the composed queries returns only the matching tools:

```otium
(sql/execute! db (find-tools "ladder" #t))
;; => [[2 "Step ladder" "ladder" 1]]

(sql/execute! db (find-tools nil #t))
;; => [[1 "Cordless drill" "power" 1] [4 "Jigsaw" "power" 1] [5 "Pipe wrench" "hand" 1] [2 "Step ladder" "ladder" 1]]
```

## Joins and grouping

Record a few loans so both tables have data:

```otium
(sql/execute! db (sql/insert-into :loans [:tool_id :borrower :returned] [1 "Maya" #t]))
(sql/execute! db (sql/insert-into :loans [:tool_id :borrower :returned] [3 "Sam" #f]))
(sql/execute! db (sql/insert-into :loans [:tool_id :borrower :returned] [4 "Priya" #f]))
```

Qualify column names with a dot inside the keyword (`:loans.borrower`,
`:tools.name`) when joining tables with `join` or `left-join`:

```otium
(sql/execute! db
  (sql/select [:loans.borrower :tools.name]
              (from :loans)
              (join :tools (= :loans.tool_id :tools.id))
              (where (= :loans.returned #f))
              (order-by :loans.borrower)))
;; => [["Priya" "Jigsaw"] ["Sam" "Extension ladder"]]
```

Aggregate functions such as `count`, `sum`, `avg`, `min`, and `max` work inside
column lists and `order-by`. Pair them with `group-by` to summarize rows:

```otium
(sql/execute! db
  (sql/select [:tools.category (count :*)]
              (from :loans)
              (join :tools (= :loans.tool_id :tools.id))
              (group-by :tools.category)
              (order-by (desc (count :*)))))
;; => [["power" 2] ["ladder" 1]]
```

## Raw SQL for updates and deletes

The query forms cover `SELECT` and `INSERT`. For statements they do not cover,
such as `UPDATE`, `DELETE`, or schema changes, use `sql/raw` with a `?`
placeholder for each value:

```otium
(sql/execute! db
  (sql/raw "update tools set available = ? where id = ?" #f 4))

(sql/execute! db
  (sql/select [:name :available]
              (from :tools)
              (where (= :id 4))))
;; => [["Jigsaw" 0]]

(sql/execute! db
  (sql/raw "delete from loans where returned = ?" #t))

(sql/execute! db
  (sql/select [(count :*)] (from :loans)))
;; => [[2]]
```

`sql/raw` treats its SQL string as trusted code and sends it directly to SQLite.
Never interpolate user input or untrusted strings into that text; always pass
values as separate arguments after the SQL string.

## Transactions

When several changes must succeed or fail together, open a transaction with
`sql/transaction` inside `with`. If the body finishes normally, the transaction
commits. If an error unwinds out of the body, the transaction rolls back every
change made inside it.

Lending a tool inserts a loan row and marks the tool unavailable in one unit of
work:

```otium
(def (lend-tool! db tool-id borrower)
  (with ((_ (sql/transaction db)))
    (sql/execute! db
      (sql/insert-into :loans [:tool_id :borrower :returned] [tool-id borrower #f]))
    (sql/execute! db
      (sql/raw "update tools set available = ? where id = ?" #f tool-id))))

(lend-tool! db 1 "Leo")

(sql/execute! db
  (sql/select [:name :available] (from :tools) (where (= :id 1))))
;; => [["Cordless drill" 0]]
```

If an error happens before the `with` body finishes, SQLite discards the earlier
update:

```otium
(try
  (with ((_ (sql/transaction db)))
    (sql/execute! db
      (sql/raw "update tools set available = ? where id = ?" #f 2))
    (error "borrower card expired"))
  (catch (error? problem)
    (condition-message problem)))
;; => "borrower card expired"

(sql/execute! db
  (sql/select [:name :available] (from :tools) (where (= :id 2))))
;; => [["Step ladder" 1]]
```

## How values are stored

Otium values map to SQLite's storage types when bound and come back as SQLite's
types when read:

- `nil` is stored as `NULL` and comes back as `nil`.
- `#t` and `#f` are stored as the integers `1` and `0`. SQLite has no separate
  boolean type, so they come back as `1` and `0`.
- Exact integers, floating-point numbers, strings, and bytevectors round-trip as
  integers, floats, text, and blobs.

```otium
(sql/execute! db
  (sql/select [:name :available :notes]
              (from :tools)
              (where (in :id [1 2]))
              (order-by :id)))
;; => [["Cordless drill" 0 "Includes charger"] ["Step ladder" 1 nil]]
```

## Handling database errors

When SQLite rejects a statement, such as a duplicate value in a `unique` column,
`ext.sqlite` raises a condition of type `'sqlite-error`. Catch it with
[`try`](/reference/otium.core/#try) and
[`type-pred`](/reference/otium.core/#type-pred), and read its message with
[`condition-message`](/reference/otium.core/#condition-message):

```otium
(try
  (sql/execute! db
    (sql/insert-into :tools [:name :category] ["Cordless drill" "power"]))
  (catch ((type-pred 'sqlite-error) problem)
    (condition-message problem)))
;; => "UNIQUE constraint failed: tools.name"
```

See [Errors and recovery](../guide/errors.md) for more on catching conditions
and inspecting their fields.

## Prepared statements and concurrency

`sql/execute!` prepares a statement, collects every row into an array, and
finalizes the statement in one call. For bulk inserts or result sets too large
to hold in memory at once, use `sql/prepare` inside `with`, rebind parameters
with `sql/bind!`, and read one row at a time with `sql/step!`.

Every SQLite call runs through foreign functions on Otium's single native
thread, so a query blocks all other Otium threads until SQLite returns. Keep
queries short or indexed when sharing a process with other threads.

<!-- generated from sqlite.md.spec sha256:77820a9acfd803da3d456baeb32f3f8a9de88b400d32bbc12cace8500c1e6976 -->
