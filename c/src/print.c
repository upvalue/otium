/* The printed forms of values, and the buffer they are written to. Printing
 * never allocates on the managed heap, so error messages can be made while
 * unrooted values are about. */
#include "internal.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static char* reserve_out(oti_out* out, size_t n) {
  if (out->failed) return NULL;
  /* One more for the NUL oti_out_data adds. */
  if (n >= SIZE_MAX / 2 - out->length) {
    out->failed = true;
    return NULL;
  }
  if (!out->bytes && n < sizeof(out->small)) {
    out->bytes = out->small;
    out->capacity = sizeof(out->small);
    return out->bytes;
  }
  if (out->length + n >= out->capacity) {
    size_t capacity = out->capacity ? out->capacity : sizeof(out->small);
    while (capacity <= out->length + n) capacity *= 2;
    char* grown;
    if (out->bytes == out->small) {
      grown = malloc(capacity);
      if (grown && out->length) memcpy(grown, out->small, out->length);
    } else grown = realloc(out->bytes, capacity);
    if (grown) {
      out->bytes = grown;
      out->capacity = capacity;
    } else out->failed = true;
  }
  return out->failed ? NULL : out->bytes + out->length;
}

void oti_put(oti_out* out, const char* bytes, size_t n) {
  char* to = reserve_out(out, n);
  if (!to) return;
  if (n) memcpy(to, bytes, n);
  out->length += n;
}

void oti_puts(oti_out* out, const char* text) { oti_put(out, text, strlen(text)); }

void oti_putf(oti_out* out, const char* format, ...) {
  char text[128];
  va_list args;
  va_start(args, format);
  int n = vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  if (n > 0) oti_put(out, text, (size_t)n < sizeof(text) ? (size_t)n : sizeof(text) - 1);
}

const char* oti_out_data(oti_out* out) {
  if (!reserve_out(out, 0)) return NULL;
  out->bytes[out->length] = 0;
  return out->bytes;
}

void oti_out_free(oti_out* out) {
  if (out->bytes && out->bytes != out->small) free(out->bytes);
  out->bytes = NULL;
  out->length = out->capacity = 0;
}

/* Writes n bytes of text as a string literal. */
static void print_string_literal(oti_out* out, const unsigned char* s, size_t n) {
  oti_puts(out, "\"");
  for (size_t i = 0; i < n; i++) {
    switch (s[i]) {
      case '"': oti_puts(out, "\\\""); break;
      case '\\': oti_puts(out, "\\\\"); break;
      case '\n': oti_puts(out, "\\n"); break;
      case '\r': oti_puts(out, "\\r"); break;
      case '\t': oti_puts(out, "\\t"); break;
      case 0: oti_puts(out, "\\0"); break;
      case 27: oti_puts(out, "\\e"); break;
      default:
        if (s[i] < 32 || s[i] == 127) oti_putf(out, "\\x%x;", s[i]);
        else oti_put(out, (const char*)&s[i], 1);
    }
  }
  oti_puts(out, "\"");
}

/* The bytes of a buffer shown before its printed form is cut short. */
#define PRINT_BUFFER_LIMIT 40

/* #<kind name>, or #<kind> when there is no name. */
static void print_named(oti_out* out, const char* kind, const char* name) {
  oti_puts(out, "#<");
  oti_puts(out, kind);
  if (name) oti_puts(out, " ");
  if (name) oti_puts(out, name);
  oti_puts(out, ">");
}

/* A builtin's name without its namespace prefix: otium.ffi/malloc prints as
 * malloc. The division builtin is named "/" itself. */
static const char* builtin_print_name(unsigned id) {
  const char* name = oti_builtin_defs[id]->name;
  const char* slash = name ? strrchr(name, '/') : NULL;
  return slash && slash != name && slash[1] ? slash + 1 : name;
}

/* rt is NULL when printing from a place that has no state, which only prints
 * names; closures and natives then print without theirs. */
static void print_value(ot_state* rt, oti_out* out, ot_value v, unsigned depth) {
  if (depth > 100) {
    oti_puts(out, "...");
    return;
  }
  if (ot_is_int(v)) {
    oti_putf(out, "%" PRIdPTR, ot_to_int(v));
    return;
  }
  if (v == OT_NIL) oti_puts(out, "nil");
  else if (v == OT_FALSE) oti_puts(out, "#f");
  else if (v == OT_TRUE) oti_puts(out, "#t");
  else if (v == OT_EMPTY) oti_puts(out, "()");
  else if (v == OT_EOF) oti_puts(out, "#<eof>");
  else if ((v & 255) == TAG_CHAR) {
    uint32_t cp = (uint32_t)(v >> 8);
    char bytes[4];
    if (!depth) {
      size_t n = oti_utf8_encode(cp, bytes);
      oti_put(out, bytes, n);
    } else if (cp == 0) oti_puts(out, "#\\nul");
    else if (cp == 32) oti_puts(out, "#\\space");
    else if (cp == 10) oti_puts(out, "#\\newline");
    else if (cp == 9) oti_puts(out, "#\\tab");
    else if (cp == 13) oti_puts(out, "#\\return");
    else if (cp < 32 || (cp >= 127 && cp < 160)) oti_putf(out, "#\\x%x", cp);
    else {
      oti_puts(out, "#\\");
      size_t n = oti_utf8_encode(cp, bytes);
      oti_put(out, bytes, n);
    }
  } else if ((v & 255) == TAG_BUILTIN)
    print_named(out, "function", builtin_print_name((unsigned)(v >> 8)));
  else if (!value_is_ptr(v)) oti_putf(out, "#<unknown %#" PRIxPTR ">", (uintptr_t)v);
  else switch (object_kind(v)) {
      case K_FLOAT: {
        char buffer[64];
        oti_format_float(oti_as_float(v)->value, buffer, sizeof(buffer));
        oti_puts(out, buffer);
        break;
      }
      case K_STRING:
      case K_SYMBOL:
      case K_KEYWORD:
        if (oti_kind(v, K_STRING) && depth)
          print_string_literal(out, oti_bytes_data(v), oti_bytes_length(v));
        else oti_put(out, (const char*)oti_bytes_data(v), oti_bytes_length(v));
        break;
      case K_BUFFER: {
        oti_buffer_obj* b = oti_as_buffer(v);
        const unsigned char* bytes = b->length ? oti_as_buffer_data(b->data)->bytes : NULL;
        size_t n = b->length;
        /* Displayed on its own, a buffer is its text, like a string. */
        if (!depth) {
          if (n) oti_put(out, (const char*)bytes, n);
          break;
        }
        bool cut = n > PRINT_BUFFER_LIMIT;
        if (cut) {
          /* Back up to the start of a character. */
          n = PRINT_BUFFER_LIMIT;
          while (n && (bytes[n] & 0xc0) == 0x80) n--;
        }
        oti_puts(out, "#<buffer ");
        print_string_literal(out, bytes, n);
        oti_puts(out, cut ? "...>" : ">");
        break;
      }
      case K_PARAM:
        oti_puts(out, "#<param ");
        print_value(rt, out, oti_as_param(v)->name, depth + 1);
        oti_puts(out, ">");
        break;
      case K_RECORD:
      case K_RECORD_TYPE: {
        bool descriptor = oti_kind(v, K_RECORD_TYPE);
        oti_puts(out, descriptor ? "#<record-type " : "#<record ");
        print_value(rt, out, oti_as_record_type(descriptor ? v : oti_as_record(v)->type)->name,
                    depth + 1);
        oti_puts(out, ">");
        break;
      }
      case K_INSTANCE:
        oti_puts(out, "#<");
        print_value(rt, out, oti_as_class(oti_as_instance(v)->type)->name, depth + 1);
        oti_puts(out, ">");
        break;
      case K_CLASS:
        oti_puts(out, "#<class ");
        print_value(rt, out, oti_as_class(v)->name, depth + 1);
        oti_puts(out, ">");
        break;
      case K_PORT: oti_port_repr(out, v); break;
      case K_RESTART:
        oti_puts(out, "#<restart ");
        print_value(rt, out, oti_as_restart(v)->name, depth + 1);
        oti_puts(out, ">");
        break;
      case K_BYTEVECTOR:
        oti_puts(out, "#u8(");
        for (size_t i = 0; i < oti_bytes_length(v); i++) {
          if (i) oti_puts(out, " ");
          oti_putf(out, "%u", oti_bytes_data(v)[i]);
        }
        oti_puts(out, ")");
        break;
      case K_ARRAY: {
        oti_array_obj* info = oti_as_array(v);
        ot_value* items = info->length ? oti_as_array_data(info->data)->items : NULL;
        oti_puts(out, "[");
        for (size_t i = 0; i < info->length; i++) {
          if (i) oti_puts(out, " ");
          print_value(rt, out, items[i], depth + 1);
        }
        oti_puts(out, "]");
        break;
      }
      case K_TABLE: {
        oti_table_obj* info = oti_as_table(v);
        ot_value* entries = info->used ? oti_as_table_data(info->data)->entries : NULL;
        oti_puts(out, "{");
        size_t printed = 0;
        for (size_t i = 0; i < info->used; i++)
          if (entries[2 * i + 1] != OT_NIL) {
            if (printed++) oti_puts(out, " ");
            print_value(rt, out, entries[2 * i], depth + 1);
            oti_puts(out, " ");
            print_value(rt, out, entries[2 * i + 1], depth + 1);
          }
        oti_puts(out, "}");
        break;
      }
      case K_PAIR: {
        oti_puts(out, "(");
        unsigned count = 0;
        while (oti_kind(v, K_PAIR) && count++ < 1000) {
          if (count > 1) oti_puts(out, " ");
          print_value(rt, out, oti_car(v), depth + 1);
          v = oti_cdr(v);
        }
        if (v != OT_EMPTY) {
          oti_puts(out, " . ");
          print_value(rt, out, v, depth + 1);
        }
        oti_puts(out, ")");
        break;
      }
      case K_CLOSURE: {
        const oti_function* fn = rt ? oti_closure_fn(rt, v) : NULL;
        print_named(out, "function", fn ? fn->name : NULL);
        break;
      }
      case K_MACRO: {
        ot_value expander = oti_as_macro(v)->expander;
        const oti_function* fn =
            rt && oti_kind(expander, K_CLOSURE) ? oti_closure_fn(rt, expander) : NULL;
        print_named(out, "macro", fn ? fn->name : NULL);
        break;
      }
      case K_GENERIC:
        if (oti_as_generic(v)->name == OT_NIL) {
          oti_puts(out, "#<next-method>");
          break;
        }
        oti_puts(out, "#<function ");
        print_value(rt, out, oti_as_generic(v)->name, depth + 1);
        oti_puts(out, ">");
        break;
      case K_NATIVE: print_named(out, "function", rt ? oti_native_name(rt, v) : NULL); break;
      case K_FOREIGN_FUNCTION:
      case K_FOREIGN_LIBRARY:
      case K_FOREIGN_LAYOUT:
      case K_POINTER: oti_foreign_repr(out, v); break;
      case K_HOST_OBJECT: print_named(out, oti_host_object_name(v), NULL); break;
      case K_THREAD: {
        ot_value name = oti_thread_name(v);
        oti_puts(out, "#<thread");
        if (name != OT_NIL) {
          oti_puts(out, " ");
          print_value(rt, out, name, depth + 1);
        }
        oti_puts(out, ">");
        break;
      }
      case K_WAITQ: oti_puts(out, "#<wait-queue>"); break;
      case K_TIMER: oti_puts(out, "#<timer>"); break;
      case K_BOX: oti_puts(out, "#<box>"); break;
      case K_LAYOUT: oti_puts(out, "#<layout>"); break;
      default: oti_putf(out, "#<object %u>", (unsigned)object_kind(v)); break;
    }
}

void oti_print(ot_state* rt, oti_out* out, ot_value value, bool write) {
  /* Text on its own, the common case, is copied as it is. */
  if (!write && oti_kind(value, K_STRING))
    oti_put(out, (const char*)oti_bytes_data(value), oti_bytes_length(value));
  else print_value(rt, out, value, write);
}

static void print_to(ot_state* rt, FILE* file, ot_value value, bool write) {
  oti_out out = {0};
  oti_print(rt, &out, value, write);
  if (out.length) fwrite(out.bytes, 1, out.length, file);
  oti_out_free(&out);
}

void ot_print(ot_state* rt, FILE* out, ot_value value) { print_to(rt, out, value, false); }

void ot_write(ot_state* rt, FILE* out, ot_value value) { print_to(rt, out, value, true); }
