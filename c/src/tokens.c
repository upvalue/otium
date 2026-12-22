#include "internal.h"
#include <stdlib.h>
#include <string.h>

static bool validate(ot_state* rt, const char* text, size_t length) {
  size_t position = 0;
  for (;;) {
    if (!ot_poll_interrupt(rt)) return false;
    oti_reader r;
    oti_reader_init(&r, text, length, OTI_SOURCE_LIMIT);
    r.position = position;
    oti_ast* form = oti_reader_next(&r);
    bool done = form == NULL, ok = r.error == NULL;
    position = r.position;
    if (!ok) {
      oti_coded_error(rt, r.error_code, r.error);
      rt->error.offset = r.error_offset;
    }
    oti_reader_destroy(&r);
    if (!ok || done) return ok;
  }
}

static bool advance(ot_state* rt, const char* text, size_t end, size_t* position, size_t* line,
                    size_t* column, bool* cr) {
  while (*position < end) {
    unsigned char c = (unsigned char)text[*position];
    size_t next = oti_utf8_scalar((const unsigned char*)text, *position, end);
    if (!next || !c) {
      oti_error(rt, "invalid source character");
      rt->error.offset = *position;
      return false;
    }
    if (c == '\r') {
      (*line)++;
      *column = 0;
    } else if (c == '\n') {
      if (!*cr) (*line)++;
      *column = 0;
    } else (*column)++;
    *cr = c == '\r';
    *position = next;
  }
  return true;
}

EXPORT_BUILTIN(oti_tokens) {
  if (!oti_kind(rt->stack[first], K_STRING))
    return oti_fail_type(rt, "otium.reader/tokens", "a source string", rt->stack[first]);
  size_t length = oti_bytes_length(rt->stack[first]);
  char* text = oti_strndup(rt, (const char*)oti_bytes_data(rt->stack[first]), length);
  if (!text) return 0;
  if (!validate(rt, text, length)) {
    free(text);
    return 0;
  }
  ot_value live[] = {OT_EMPTY, OT_NIL};
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, live, 2);
  size_t position = 0, line = 0, column = 0, last_line = 0;
  bool cr = false, ok = true;
  while (ok && position < length) {
    if (!ot_poll_interrupt(rt)) {
      ok = false;
      break;
    }
    size_t end = position;
    while (end < length && oti_reader_space((unsigned char)text[end])) end++;
    if (!advance(rt, text, end, &position, &line, &column, &cr)) {
      ok = false;
      break;
    }
    if (position == length) break;
    size_t start = position, start_line = line, start_column = column, gap = line - last_line;
    const char* kind = ":atom";
    unsigned char c = (unsigned char)text[start];
    end = start + 1;
    if (c == ';') {
      kind = ":comment";
      while (end < length && text[end] != '\r' && text[end] != '\n') end++;
    } else if (c == '"') {
      kind = ":string";
      while (end < length) {
        if (text[end++] == '"') break;
        if (text[end - 1] == '\\' && end < length) end++;
      }
    } else if (strchr("([{", c)) kind = ":open";
    else if (strchr(")]}", c)) kind = ":close";
    else if (strchr("'`,", c)) {
      kind = ":prefix";
      if (c == ',' && end < length && text[end] == '@') end++;
    } else if (length - start >= 2 && c == '#' && text[start + 1] == '`') {
      kind = ":prefix";
      end = start + 2;
    } else if (length - start >= 4 && !memcmp(text + start, "#u8(", 4)) {
      kind = ":open";
      end = start + 4;
    } else {
      if (length - start >= 2 && c == '#' && text[start + 1] == '\\') {
        end = oti_utf8_scalar((unsigned char*)text, start + 2, length);
        if (!end) {
          oti_error(rt, "invalid character token");
          ok = false;
          break;
        }
        if (oti_reader_delimiter((unsigned char)text[start + 2])) goto span;
      }
      while (end < length && !oti_reader_delimiter((unsigned char)text[end])) end++;
    }
  span:
    if (!advance(rt, text, end, &position, &line, &column, &cr)) {
      ok = false;
      break;
    }
    last_line = line;
    /* (kind text line column gap) */
    size_t base = rt->sp;
    oti_push(rt, oti_name(rt, K_KEYWORD, kind));
    oti_push(rt, oti_text(rt, K_STRING, text + start, end - start));
    oti_push(rt, ot_int((intptr_t)start_line));
    oti_push(rt, ot_int((intptr_t)start_column));
    oti_push(rt, ot_int((intptr_t)gap));
    ot_value token = oti_pop_list(rt, base), node = token ? oti_cons(rt, token, OT_EMPTY) : 0;
    ok = node != 0;
    if (ok) {
      if (live[0] == OT_EMPTY) live[0] = node;
      else oti_as_pair(live[1])->cdr = node;
      live[1] = node;
    }
  }
  ot_value result = ok ? live[0] : 0;
  oti_roots_pop(&rt->heap, &roots);
  free(text);
  return result;
}
