# ✨ Foreign functions

When a C library already does what you need, the
[otium.ffi](/reference/otium.ffi/) namespace lets you load that shared library
and call its functions directly from Otium.

C shared libraries carry symbol names, not type signatures. Otium knows only
what you tell it about a C function's arguments, return type, and memory layout.
If your description disagrees with the C prototype, Otium cannot catch the
mismatch, and the call can corrupt memory or crash the process instead of
raising an error.

## A first call

Calling a C function takes two steps: open the shared library with
[`open-library`](/reference/otium.ffi/#open-library), then describe the function
you want with [`bind`](/reference/otium.ffi/#bind). That gives you an ordinary
Otium procedure.

[`c-library`](/reference/otium.ffi/#c-library) lists the standard C library
paths for macOS and Linux, so you can open it without checking the operating
system yourself:

```otium
(require otium.ffi :as ffi)

(def libc (ffi/open-library ffi/c-library))
(def c-abs (ffi/bind libc "abs" '(int) 'int #f))

(c-abs -42) ; => 42
```

`ffi/open-library` takes a list of candidate names and returns the first one the
system loader can open. To load another library across platforms, pass both
names in one list. On macOS, shared libraries end in `.dylib` (for example
`"libsqlite3.dylib"` or a full path like
`"/opt/homebrew/lib/libsqlite3.dylib"`). On Linux, they end in `.so` and often
include a version suffix (such as `"libsqlite3.so.0"` or `"libsqlite3.so"`):

```otium
(def sqlite (ffi/open-library '("libsqlite3.dylib" "libsqlite3.so.0" "libsqlite3.so")))
```

## Describing a function

`ffi/bind` takes five arguments: the opened library, the C symbol name as a
string, a list of argument types, the return type, and a boolean saying whether
the call may block or run long.

The table below lists the common C types and how they map to Otium values.

| C type | FFI type | Otium value |
| --- | --- | --- |
| `void` | `'void` | `#f` (return type only) |
| `bool` | `'bool` | `#t` or `#f` |
| `int8_t`, `uint8_t`, `int16_t`, `uint16_t`, `int32_t`, `uint32_t`, `int64_t`, `uint64_t` | `'i8`, `'u8`, `'i16`, `'u16`, `'i32`, `'u32`, `'i64`, `'u64` | exact integer |
| `short`, `unsigned short`, `int`, `unsigned int`, `long`, `unsigned long`, `size_t`, `ptrdiff_t` | `'short`, `'ushort`, `'int`, `'uint`, `'long`, `'ulong`, `'size-t`, `'ptrdiff-t` | exact integer |
| `float`, `double` | `'float`, `'double` | number (returned as float) |
| `void *`, `T *` | `'pointer` | pointer, or [`null`](/reference/otium.ffi/#null) |
| `const char *` | `'utf8` | string, or `ffi/null` |
| `struct S` (by value) | layout from `define-struct!` | owning pointer to struct bytes |

Otium integers are 63-bit signed values (`-2^62` to `2^62 - 1`). Passing or
receiving a 64-bit C integer outside that range raises a range error.

The fifth argument to `ffi/bind` is a strict boolean (`#t` or `#f`). Pass `#t`
for calls that may block on I/O, sleep, or run for a noticeable time, and `#f`
for quick calls like `abs` or `strlen`.

Otium runs all of its threads on one native thread, so any foreign call holds up
every other Otium thread until C returns. See [Concurrency](concurrency.md) for
how Otium threads share that thread.

## Strings in and out

Use `'utf8` when C expects or returns a null-terminated UTF-8 string
(`const char *`):

```otium
(def c-strlen (ffi/bind libc "strlen" '(utf8) 'size-t #f))
(c-strlen "hello") ; => 5

(def c-strerror (ffi/bind libc "strerror" '(int) 'utf8 #f))
(c-strerror 2) ; => "No such file or directory"
```

When a `'utf8` function returns `NULL`, Otium returns `ffi/null`. Because only
`nil` and `#f` are falsy in Otium, `ffi/null` is truthy; test for it with
`null-pointer?`:

```otium
(def c-getenv (ffi/bind libc "getenv" '(utf8) 'utf8 #f))
(ffi/null-pointer? (c-getenv "OTIUM_NO_SUCH_VAR")) ; => #t
```

For a `'utf8` argument, Otium copies the string into a temporary null-terminated
buffer for the duration of the call and frees that copy when the call returns.
If the C function stores the pointer for later use, allocate the string yourself
with `alloc-utf8`, pass it as `'pointer`, and free it with `free!` once C no
longer needs it.

For a `'utf8` return value, Otium copies the bytes into an Otium string and
leaves the C pointer untouched. If C expects the caller to free a returned
string, declare the return type as `'pointer`, read it with `read-utf8`, and
pass the pointer to the library's free function.

## Memory that C fills in

Many C functions write their output into a buffer the caller supplies. Allocate
native memory with [`alloc`](/reference/otium.ffi/#alloc), pass the pointer to
C, read elements with [`ref`](/reference/otium.ffi/#ref) (or write them with
[`set!`](/reference/otium.ffi/#set!)), and release the buffer with `ffi/free!`.

Put `ffi/free!` in a `defer` so the buffer is released even if an error unwinds
the block. See [Errors and recovery](errors.md) for how `defer` and `with`
handle cleanup.

```otium
(def c-memset (ffi/bind libc "memset" '(pointer int size-t) 'pointer #f))

(let ((buf (ffi/alloc 'u8 4)))
  (defer
    (begin
      (c-memset buf 65 4)
      (ffi/ref buf 'u8 0)) ; => 65
    (ffi/free! buf)))
```

`ffi/alloc` takes a type and an element count, and zeroes the memory. `ffi/ref`
and `ffi/set!` take the pointer, element type, and zero-based element index,
checking bounds and alignment on memory that Otium allocated.

Who frees a pointer depends on who allocated it:

- Memory you allocate with `ffi/alloc` or `ffi/alloc-utf8`, and structs returned
  by value from C, are owned by Otium. Free them with `ffi/free!`. Calling
  `ffi/free!` on `ffi/null` or an already freed pointer does nothing.
- Memory allocated by C (for example from `malloc` or a library's constructor)
  is owned by C. Free it with the library's own free or close function. Calling
  `ffi/free!` on a pointer returned by C raises an error.

## Structs

Describe a C `struct` by listing its fields in declaration order with
[`define-struct!`](/reference/otium.ffi/#define-struct!). Otium computes the C
field offsets, alignment, and total size from that list.

The standard library function `div` returns a `div_t` struct
(`struct { int quot; int rem; }`) by value. Because C returns the struct by
value, Otium allocates an owning buffer for the result, so you read its fields
with [`field-ref`](/reference/otium.ffi/#field-ref) and free it in a `defer`:

```otium
(def DivT (ffi/define-struct! 'DivT '((quot int) (rem int))))
(def c-div (ffi/bind libc "div" '(int int) DivT #f))

(let ((result (c-div 17 5)))
  (defer
    (list (ffi/field-ref result DivT '(quot))
          (ffi/field-ref result DivT '(rem))) ; => (3 2)
    (ffi/free! result)))
```

To pass a struct to C (either by value, using the layout in `ffi/bind`, or by
pointer, using `'pointer`), allocate it with `ffi/alloc` and populate fields
with [`field-set!`](/reference/otium.ffi/#field-set!):

```otium
(let ((pair (ffi/alloc DivT 1)))
  (defer
    (begin
      (ffi/field-set! pair DivT '(quot) 3)
      (ffi/field-set! pair DivT '(rem) 2)
      (list (ffi/field-ref pair DivT '(quot))
            (ffi/field-ref pair DivT '(rem)))) ; => (3 2)
    (ffi/free! pair)))
```

The field path is a list of field names, and for nested structs or inline arrays
(declared as `(array type count)`) the path can step through nested names and
integer indexes.

## Variadic functions

To bind a C function whose prototype ends in `...`, put `:varargs` in the
argument list where `...` appears, followed by the concrete types you will pass
through that binding. If you need to call the same variadic function with
different argument combinations, bind one procedure per signature.

Here is `snprintf` bound to format one string and one integer:

```otium
(def format-pair
  (ffi/bind libc "snprintf" '(pointer size-t utf8 :varargs utf8 int) 'int #f))

(let ((buf (ffi/alloc 'u8 64)))
  (defer
    (begin
      (format-pair buf 64 "%s=%d" "port" 8080)
      (ffi/read-utf8 buf 64)) ; => "port=8080"
    (ffi/free! buf)))
```

C widens variadic arguments smaller than `int` (`bool`, `i8`, `u8`, `i16`,
`u16`, `short`, `ushort`) to `int`, and widens `float` to `double`. Otium
rejects those narrow types after `:varargs`; declare them as `int` and `double`
instead.

## When a call fails

Failures fall into two groups: errors that Otium detects and raises, and failure
codes that C returns.

Otium raises an FFI condition, matched by
[`error?`](/reference/otium.ffi/#error?), when a library cannot be opened, a
symbol is missing, an argument has the wrong type or count, a number does not
fit the C type, a `'utf8` string contains invalid UTF-8, or you access a null,
freed, or out-of-bounds Otium pointer.
[`error-reason`](/reference/otium.ffi/#error-reason) returns a symbol describing
the failure (`'load`, `'symbol`, `'arity`, `'type`, `'range`, `'encoding`,
`'null`, `'bounds`, or `'released`):

```otium
(try
  (ffi/bind libc "no_such_function" '() 'void #f)
  (catch (ffi/error? err) (ffi/error-reason err))) ; => symbol

(try
  (let ((buf (ffi/alloc 'u8 1)))
    (defer
      (ffi/set! buf 'u8 0 300)
      (ffi/free! buf)))
  (catch (ffi/error? err) (ffi/error-reason err))) ; => range
```

C functions themselves report errors through return values such as `-1`, `0`,
`NULL`, or an error code. Otium returns those values directly, so you check them
the same way you would in C (for example, checking `ffi/null-pointer?` on a
returned pointer or testing an integer status code). Otium also cannot verify
that your declared types match the C function or that a pointer returned by C is
valid and large enough for the reads you perform on it.

## Binding a whole library with `defbindings`

When a module wraps several functions from one library,
[`defbindings`](/reference/otium.ffi/#defbindings) declares them together and
generates a loader function that opens the library and binds every entry at
once:

```otium
(ffi/defbindings c-lib
                 load-c-lib!
                 (lib-abs "abs" (int) int #f)
                 (lib-strlen "strlen" (utf8) size-t #f)
                 ((private %lib-getenv) "getenv" (utf8) utf8 #f))

(load-c-lib! ffi/c-library)
(list (lib-abs -9) (lib-strlen "otium")) ; => (9 5)
```

Before you call the loader (`load-c-lib!`), the library variable (`c-lib`) and
each bound name start as `nil`. Calling the loader with a path string or a list
of candidate paths opens the library and populates all the bindings. Wrap a name
in `(private name)` to define it with `def-` so it stays private to the module.

## Where foreign functions work

Desktop builds on macOS and Linux include `otium.ffi`; the browser (WebAssembly)
and embedded builds do not. For passing Otium functions to C as
[`callback`](/reference/otium.ffi/#callback) pointers, defining C unions with
[`define-union!`](/reference/otium.ffi/#define-union!), and bulk byte
operations, see the [otium.ffi reference](/reference/otium.ffi/).

<!-- generated from ffi.md.spec sha256:83058392f943a6c74006d0a6f21b3072af7d3fcc81769d7abbdb28d6a859f091 -->
