#include "internal.h"
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

struct oti_arena_block {
  oti_arena_block* next;
  size_t used, size;
  max_align_t data[];
};

static void syntax_error(oti_reader* r, size_t offset, const char* code, const char* message) {
  if (!r->error) {
    r->error = message;
    r->error_code = code;
    r->error_offset = offset;
  }
}

void oti_arena_init(oti_arena* arena, size_t limit) { *arena = (oti_arena){.limit = limit}; }

void oti_arena_destroy(oti_arena* arena) {
  oti_arena_block* b = arena->blocks;
  while (b) {
    oti_arena_block* next = b->next;
    free(b);
    b = next;
  }
  *arena = (oti_arena){0};
}

void* oti_arena_alloc(oti_arena* arena, size_t size) {
  const size_t alignment = _Alignof(max_align_t);
  if (size > SIZE_MAX - alignment) return NULL;
  size = (size + alignment - 1) / alignment * alignment;
  oti_arena_block* b = arena->blocks;
  if (!b || size > b->size - b->used) {
    size_t capacity = size > 4096 ? size : 4096;
    if (capacity > SIZE_MAX - sizeof(*b)) return NULL;
    size_t bytes = sizeof(*b) + capacity;
    if (bytes > arena->limit - arena->allocated) return NULL;
    b = malloc(bytes);
    if (!b) return NULL;
    *b = (oti_arena_block){arena->blocks, 0, capacity};
    arena->blocks = b;
    arena->allocated += bytes;
  }
  void* result = (unsigned char*)b->data + b->used;
  b->used += size;
  memset(result, 0, size);
  return result;
}

static void* reader_allocate(oti_reader* r, size_t size) {
  void* result = oti_arena_alloc(&r->arena, size);
  if (!result) syntax_error(r, r->position, NULL, "reader memory limit exceeded");
  return result;
}

void oti_reader_init(oti_reader* r, const char* source, size_t length, size_t limit) {
  *r = (oti_reader){.source = source, .length = length};
  oti_arena_init(&r->arena, limit);
}

void oti_reader_destroy(oti_reader* r) {
  oti_arena_destroy(&r->arena);
  *r = (oti_reader){0};
}

static oti_ast* node(oti_reader* r, oti_ast_kind kind, size_t offset) {
  oti_ast* a = reader_allocate(r, sizeof(*a));
  if (a) {
    a->kind = kind;
    a->offset = offset;
  }
  return a;
}

static oti_ast* text_node(oti_reader* r, oti_ast_kind kind, size_t offset, const char* s,
                          size_t n) {
  oti_ast* a = node(r, kind, offset);
  if (a) {
    a->as.text.data = s;
    a->as.text.size = n;
  }
  return a;
}

bool oti_ast_symbol(const oti_ast* a, const char* s) {
  return a && a->kind == AST_SYMBOL && a->as.text.size == strlen(s) &&
         !memcmp(a->as.text.data, s, a->as.text.size);
}

bool oti_reader_space(unsigned char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
}

bool oti_reader_delimiter(unsigned char c) {
  return oti_reader_space(c) || strchr("()[]{}\";'`,", c) != NULL;
}

static void skip(oti_reader* r) {
  while (r->position < r->length) {
    unsigned char c = (unsigned char)r->source[r->position];
    if (oti_reader_space(c)) {
      r->position++;
      continue;
    }
    if (c != ';') break;
    while (r->position < r->length && r->source[r->position] != '\n' &&
           r->source[r->position] != '\r')
      r->position++;
  }
}

static bool scalar(uint32_t c) { return c <= 0x10ffff && !(c >= 0xd800 && c <= 0xdfff); }

static int hex(unsigned char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static bool unicode_hex(const char* s, size_t n, uint32_t* value) {
  if (!n) return false;
  uint32_t v = 0;
  for (size_t i = 0; i < n; i++) {
    int digit = hex((unsigned char)s[i]);
    if (digit < 0 || v > (0x10ffffu - (unsigned)digit) / 16) return false;
    v = v * 16 + (unsigned)digit;
  }
  *value = v;
  return scalar(v);
}

static size_t utf8_decode(const char* s, size_t n, uint32_t* value) {
  if (!n) return 0;
  unsigned char c = (unsigned char)s[0];
  size_t count;
  uint32_t v, minimum;
  if (c < 0x80) {
    *value = c;
    return 1;
  }
  if (c >= 0xc2 && c <= 0xdf) {
    count = 2;
    v = c & 31;
    minimum = 0x80;
  } else if (c >= 0xe0 && c <= 0xef) {
    count = 3;
    v = c & 15;
    minimum = 0x800;
  } else if (c >= 0xf0 && c <= 0xf4) {
    count = 4;
    v = c & 7;
    minimum = 0x10000;
  } else return 0;
  if (count > n) return 0;
  for (size_t i = 1; i < count; i++) {
    c = (unsigned char)s[i];
    if ((c & 0xc0) != 0x80) return 0;
    v = (v << 6) | (c & 63);
  }
  if (v < minimum || !scalar(v)) return 0;
  *value = v;
  return count;
}

static size_t utf8_encode(char* out, uint32_t c) {
  if (c < 0x80) {
    out[0] = (char)c;
    return 1;
  }
  if (c < 0x800) {
    out[0] = (char)(0xc0 | c >> 6);
    out[1] = (char)(0x80 | (c & 63));
    return 2;
  }
  if (c < 0x10000) {
    out[0] = (char)(0xe0 | c >> 12);
    out[1] = (char)(0x80 | ((c >> 6) & 63));
    out[2] = (char)(0x80 | (c & 63));
    return 3;
  }
  out[0] = (char)(0xf0 | c >> 18);
  out[1] = (char)(0x80 | ((c >> 12) & 63));
  out[2] = (char)(0x80 | ((c >> 6) & 63));
  out[3] = (char)(0x80 | (c & 63));
  return 4;
}

static oti_ast* string(oti_reader* r, size_t start) {
  /* Find the closing quote first so many short strings do not reserve the
     * remaining source length each time. Decoding never expands that span. */
  size_t end = r->position;
  for (; end < r->length; end++) {
    if (r->source[end] == '"') break;
    if (r->source[end] == '\\' && end + 1 < r->length) end++;
  }
  if (end == r->length) {
    r->incomplete = true;
    syntax_error(r, start, "E0002", "unterminated string");
    return NULL;
  }
  char* out = reader_allocate(r, end - r->position + 1);
  if (!out) return NULL;
  size_t used = 0;
  while (r->position < end) {
    size_t at = r->position++;
    unsigned char c = (unsigned char)r->source[at];
    if (c == '\\') {
      c = (unsigned char)r->source[r->position++];
      switch (c) {
        case 'n': out[used++] = '\n'; break;
        case 'r': out[used++] = '\r'; break;
        case 't': out[used++] = '\t'; break;
        case '0': out[used++] = 0; break;
        case 'e': out[used++] = 27; break;
        case '"':
        case '\\': out[used++] = (char)c; break;
        case 'x': {
          size_t digits = r->position;
          while (r->position < end && r->source[r->position] != ';') r->position++;
          uint32_t value;
          if (r->position == end ||
              !unicode_hex(r->source + digits, r->position - digits, &value)) {
            syntax_error(r, at, "E0006", "invalid Unicode string escape");
            return NULL;
          }
          r->position++;
          used += utf8_encode(out + used, value);
          break;
        }
        default: syntax_error(r, at, "E0006", "invalid string escape"); return NULL;
      }
    } else if (c == '\r') {
      if (r->position < end && r->source[r->position] == '\n') r->position++;
      out[used++] = '\n';
    } else {
      uint32_t value;
      size_t count = utf8_decode(r->source + at, end - at, &value);
      if (!count || !value) {
        syntax_error(r, at, NULL, "invalid source character");
        return NULL;
      }
      memcpy(out + used, r->source + at, count);
      used += count;
      r->position = at + count;
    }
  }
  r->position = end + 1;
  return text_node(r, AST_STRING, start, out, used);
}

static oti_ast* character_literal(oti_reader* r, size_t start) {
  size_t begin = r->position;
  if (begin == r->length) {
    r->incomplete = true;
    syntax_error(r, start, "E0011", "missing character");
    return NULL;
  }
  uint32_t value;
  size_t count = utf8_decode(r->source + begin, r->length - begin, &value);
  if (!count || !value) {
    syntax_error(r, start, "E0011", "invalid character");
    return NULL;
  }
  r->position += count;
  if (!oti_reader_delimiter((unsigned char)r->source[begin]))
    while (r->position < r->length && !oti_reader_delimiter((unsigned char)r->source[r->position]))
      r->position++;
  size_t size = r->position - begin;
  if (size != count) {
    static const struct {
      const char* name;
      uint32_t value;
    } names[] = {{"space", 32}, {"newline", 10}, {"tab", 9}, {"return", 13}, {"nul", 0}};

    bool found = false;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
      if (strlen(names[i].name) == size && !memcmp(r->source + begin, names[i].name, size)) {
        value = names[i].value;
        found = true;
        break;
      }
    if (!found && r->source[begin] == 'x')
      found = unicode_hex(r->source + begin + 1, size - 1, &value);
    if (!found) {
      syntax_error(r, start, "E0011", "unknown character name");
      return NULL;
    }
  }
  oti_ast* a = node(r, AST_CHAR, start);
  if (a) a->as.integer = value;
  return a;
}

static oti_ast* atom(oti_reader* r, size_t start) {
  while (r->position < r->length && !oti_reader_delimiter((unsigned char)r->source[r->position]))
    r->position++;
  size_t n = r->position - start;
  const char* s = r->source + start;
  if (!n) {
    syntax_error(r, start, NULL, "invalid source character");
    return NULL;
  }
  for (size_t i = 0; i < n;) {
    uint32_t value;
    size_t count = utf8_decode(s + i, n - i, &value);
    if (!count || !value) {
      syntax_error(r, start + i, NULL, "invalid source character");
      return NULL;
    }
    i += count;
  }
  if (n == 3 && !memcmp(s, "nil", 3)) return node(r, AST_NIL, start);
  if ((n == 2 && !memcmp(s, "#t", 2)) || (n == 5 && !memcmp(s, "#true", 5))) {
    oti_ast* a = node(r, AST_BOOL, start);
    if (a) a->as.integer = 1;
    return a;
  }
  if ((n == 2 && !memcmp(s, "#f", 2)) || (n == 6 && !memcmp(s, "#false", 6)))
    return node(r, AST_BOOL, start);
  if (*s == '#') {
    syntax_error(r, start, "E0005", "reserved # syntax");
    return NULL;
  }
  if (*s == ':' && n == 1) {
    syntax_error(r, start, "E0008", "empty keyword");
    return NULL;
  }
  /* The printed forms of the non-finite floats read back. */
  if (n == 6 && (*s == '+' || *s == '-') &&
      (!memcmp(s + 1, "inf.0", 5) || !memcmp(s + 1, "nan.0", 5))) {
    oti_ast* a = node(r, AST_FLOAT, start);
    if (!a) return NULL;
    a->as.real = s[1] == 'n' ? NAN : *s == '-' ? -INFINITY : INFINITY;
    return a;
  }
  size_t sign = (*s == '+' || *s == '-');
  bool numeric =
      sign < n && (isdigit((unsigned char)s[sign]) ||
                   (s[sign] == '.' && sign + 1 < n && isdigit((unsigned char)s[sign + 1])));
  if (numeric) {
    size_t pos = sign;
    bool real = false;
    int base = 10;
    if (pos + 1 < n && s[pos] == '0' && (s[pos + 1] == 'x' || s[pos + 1] == 'X')) {
      base = 16;
      pos += 2;
      size_t digits = pos;
      while (pos < n && hex((unsigned char)s[pos]) >= 0) pos++;
      if (pos == digits) goto bad_number;
    } else {
      while (pos < n && isdigit((unsigned char)s[pos])) pos++;
      if (pos < n && s[pos] == '.') {
        real = true;
        pos++;
        while (pos < n && isdigit((unsigned char)s[pos])) pos++;
      }
      if (pos < n && (s[pos] == 'e' || s[pos] == 'E')) {
        real = true;
        pos++;
        if (pos < n && (s[pos] == '+' || s[pos] == '-')) pos++;
        size_t digits = pos;
        while (pos < n && isdigit((unsigned char)s[pos])) pos++;
        if (pos == digits) goto bad_number;
      }
    }
    if (pos != n) goto bad_number;
    char* token = reader_allocate(r, n + 1);
    if (!token) return NULL;
    memcpy(token, s, n);
    oti_ast* a = node(r, real ? AST_FLOAT : AST_INT, start);
    if (!a) return NULL;
    errno = 0;
    if (real) {
      a->as.real = strtod(token, NULL);
      if (!isfinite(a->as.real)) goto bad_number;
    } else {
      a->as.integer = strtoll(token, NULL, base);
      if (errno == ERANGE) goto bad_number;
    }
    return a;
  }
  if (*s == '.') {
    syntax_error(r, start, "E0007", "invalid dot syntax");
    return NULL;
  }
  return text_node(r, *s == ':' ? AST_KEYWORD : AST_SYMBOL, start, s, n);
bad_number:
  syntax_error(r, start, "E0004", "invalid or out-of-range number");
  return NULL;
}

static oti_ast* parse(oti_reader* r);

static oti_ast* sequence(oti_reader* r, size_t start, char close, const char* constructor) {
  oti_ast* a = node(r, AST_LIST, start);
  if (!a) return NULL;
  oti_ast** next = &a->as.list.first;
  if (constructor) {
    *next = text_node(r, AST_SYMBOL, start, constructor, strlen(constructor));
    if (!*next) return NULL;
    next = &(*next)->next;
  }
  for (;;) {
    skip(r);
    if (r->position == r->length) {
      r->incomplete = true;
      syntax_error(r, start, "E0001", "unterminated sequence");
      return NULL;
    }
    char c = r->source[r->position];
    if (c == close) {
      r->position++;
      return a;
    }
    if (c == '.' && (r->position + 1 == r->length ||
                     oti_reader_delimiter((unsigned char)r->source[r->position + 1]))) {
      if (!a->as.list.first) {
        syntax_error(r, r->position, "E0007", "dot needs a preceding element");
        return NULL;
      }
      r->position++;
      a->as.list.tail = parse(r);
      if (!a->as.list.tail) return NULL;
      skip(r);
      if (r->position == r->length || r->source[r->position] != close) {
        r->incomplete = r->position == r->length;
        syntax_error(r, r->position, "E0007", "expected closing delimiter after dotted tail");
        return NULL;
      }
      r->position++;
      return a;
    }
    *next = parse(r);
    if (!*next) return NULL;
    next = &(*next)->next;
  }
}

static oti_ast* prefix(oti_reader* r, size_t start, const char* name) {
  oti_ast* a = node(r, AST_LIST, start);
  oti_ast* symbol = text_node(r, AST_SYMBOL, start, name, strlen(name));
  if (!a || !symbol) return NULL;
  a->as.list.first = symbol;
  symbol->next = parse(r);
  return symbol->next ? a : NULL;
}

static oti_ast* parse_inner(oti_reader* r) {
  skip(r);
  size_t start = r->position;
  if (start == r->length) {
    r->incomplete = true;
    syntax_error(r, start, "E0009", "expected datum");
    return NULL;
  }
  char c = r->source[r->position++];
  switch (c) {
    case '(': return sequence(r, start, ')', NULL);
    case '[': return sequence(r, start, ']', "array");
    case '{': return sequence(r, start, '}', "table");
    case ')':
    case ']':
    case '}': syntax_error(r, start, "E0003", "unexpected closing delimiter"); return NULL;
    case '"': return string(r, start);
    case '\'': return prefix(r, start, "quote");
    case '`': return prefix(r, start, "quasiquote");
    case ',':
      if (r->position < r->length && r->source[r->position] == '@') {
        r->position++;
        return prefix(r, start, "unquote-splicing");
      }
      return prefix(r, start, "unquote");
    case '#':
      if (r->position < r->length && r->source[r->position] == '\\') {
        r->position++;
        return character_literal(r, start);
      }
      if (r->position < r->length && r->source[r->position] == '`') {
        r->position++;
        return prefix(r, start, "syntax-quote");
      }
      if (r->length - r->position >= 3 && !memcmp(r->source + r->position, "u8(", 3)) {
        r->position += 3;
        return sequence(r, start, ')', "bytevector");
      }
      break;
  }
  r->position = start;
  return atom(r, start);
}

static oti_ast* parse(oti_reader* r) {
  if (r->error) return NULL;
  if (r->depth == 512) {
    syntax_error(r, r->position, NULL, "reader nesting limit exceeded");
    return NULL;
  }
  r->depth++;
  oti_ast* a = parse_inner(r);
  r->depth--;
  return a;
}

oti_ast* oti_reader_next(oti_reader* r) {
  if (r->error) return NULL;
  skip(r);
  return r->position == r->length ? NULL : parse(r);
}

oti_ast* oti_reader_one(oti_reader* r) {
  oti_ast* a = oti_reader_next(r);
  if (!a) {
    syntax_error(r, r->position, "E0010", "expected datum");
    return NULL;
  }
  skip(r);
  if (r->position != r->length) {
    syntax_error(r, r->position, NULL, "expected one datum");
    return NULL;
  }
  return a;
}

/* --- Syntax and values ------------------------------------------------------ */

/* A form as a value. With locate, lists carry their source offsets, as
 * macros and the compiler see them. */
static ot_value syntax_datum(ot_state* rt, const oti_ast* a, bool locate) {
  switch (a->kind) {
    case AST_VALUE: return rt->constants[a->as.integer];
    case AST_NIL: return OT_NIL;
    case AST_BOOL: return a->as.integer ? OT_TRUE : OT_FALSE;
    case AST_CHAR: return ((ot_value)a->as.integer << 8) | TAG_CHAR;
    case AST_INT:
      if (a->as.integer < INTPTR_MIN / 2 || a->as.integer > INTPTR_MAX / 2) {
        bool fresh = !oti_failed(rt);
        oti_error(rt, "integer exceeds immediate range");
        if (fresh) oti_error_at(rt, a->offset);
        return 0;
      }
      return ot_int((intptr_t)a->as.integer);
    case AST_FLOAT: return oti_float(rt, a->as.real);
    case AST_STRING: return oti_text(rt, K_STRING, a->as.text.data, a->as.text.size);
    case AST_SYMBOL:
    case AST_KEYWORD: {
      unsigned kind = a->kind == AST_SYMBOL ? K_SYMBOL : K_KEYWORD;
      ot_value found = oti_text_constant(rt, kind, kind == K_SYMBOL ? a->symbol_id : 0,
                                         a->as.text.data, a->as.text.size);
      if (found) return found;
      ot_value v = oti_text(rt, kind, a->as.text.data, a->as.text.size);
      if (v && kind == K_SYMBOL) oti_symbol_set_id(v, a->symbol_id);
      if (v && oti_constant(rt, v) == UINT32_MAX) return 0;
      return v;
    }
    case AST_LIST: {
      ot_value slots[] = {OT_EMPTY, OT_EMPTY, OT_NIL};
      oti_roots roots;
      oti_roots_push(&rt->heap, &roots, slots, 3);
      for (const oti_ast* item = a->as.list.first; item; item = item->next) {
        slots[2] = syntax_datum(rt, item, locate);
        if (!slots[2]) break;
        bool located = locate && slots[0] == OT_EMPTY;
        ot_value pair = oti_alloc(rt, K_PAIR, 2, located ? OTI_LOCATED_PAIR_BYTES : 0);
        if (!pair) break;
        if (located) oti_pair_set_offset(pair, a->offset);
        oti_as_pair(pair)->car = slots[2];
        oti_as_pair(pair)->cdr = OT_EMPTY;
        if (slots[0] == OT_EMPTY) slots[0] = pair;
        else oti_as_pair(slots[1])->cdr = pair;
        slots[1] = pair;
      }
      if (!oti_failed(rt) && a->as.list.tail) {
        slots[2] = syntax_datum(rt, a->as.list.tail, locate);
        if (slots[2]) oti_as_pair(slots[1])->cdr = slots[2];
      }
      ot_value result = oti_failed(rt) ? 0 : slots[0];
      oti_roots_pop(&rt->heap, &roots);
      return result;
    }
  }
  return 0;
}

ot_value oti_ast_datum(ot_state* rt, const oti_ast* form, bool locate) {
  return syntax_datum(rt, form, locate);
}

static oti_ast* syntax_failed(ot_state* rt, const char* message) {
  oti_error(rt, message);
  return NULL;
}

/* A value as syntax, copied into a host arena so it never holds heap
 * pointers. Lists without offsets take their enclosing list's. */
static oti_ast* value_syntax(ot_state* rt, oti_arena* arena, ot_value v, size_t offset,
                             unsigned depth) {
  if (depth > 256) return syntax_failed(rt, "macro syntax nesting limit exceeded");
  oti_ast* a = oti_arena_alloc(arena, sizeof(*a));
  if (!a) return syntax_failed(rt, "macro syntax memory limit exceeded");
  size_t located;
  if (oti_pair_offset(v, &located)) offset = located;
  a->offset = offset;
  if (v == OT_NIL) a->kind = AST_NIL;
  else if (v == OT_TRUE || v == OT_FALSE) {
    a->kind = AST_BOOL;
    a->as.integer = v == OT_TRUE;
  } else if (ot_is_int(v)) {
    a->kind = AST_INT;
    a->as.integer = ot_to_int(v);
  } else if ((v & 255) == TAG_CHAR) {
    a->kind = AST_CHAR;
    a->as.integer = v >> 8;
  } else if (oti_kind(v, K_FLOAT)) {
    a->kind = AST_FLOAT;
    a->as.real = oti_as_float(v)->value;
  } else if (oti_kind(v, K_STRING) || oti_kind(v, K_SYMBOL) || oti_kind(v, K_KEYWORD)) {
    a->kind = oti_kind(v, K_STRING) ? AST_STRING : oti_kind(v, K_SYMBOL) ? AST_SYMBOL : AST_KEYWORD;
    size_t n;
    const char* text = oti_text_bytes(v, &n);
    char* copy = oti_arena_alloc(arena, n + 1);
    if (!copy) return syntax_failed(rt, "macro syntax memory limit exceeded");
    memcpy(copy, text, n);
    copy[n] = 0;
    a->as.text.data = copy;
    a->as.text.size = n;
    if (a->kind == AST_SYMBOL) a->symbol_id = oti_symbol_id(v);
  } else if (v == OT_EMPTY || oti_kind(v, K_PAIR)) {
    a->kind = AST_LIST;
    oti_ast** next = &a->as.list.first;
    ot_value slow = v, fast = v;
    while (oti_kind(v, K_PAIR)) {
      *next = value_syntax(rt, arena, oti_car(v), offset, depth + 1);
      if (!*next) return NULL;
      next = &(*next)->next;
      v = oti_cdr(v);
      if (oti_kind(slow, K_PAIR)) slow = oti_cdr(slow);
      for (unsigned i = 0; i < 2 && oti_kind(fast, K_PAIR); i++) fast = oti_cdr(fast);
      if (oti_kind(fast, K_PAIR) && fast == slow) return syntax_failed(rt, "cyclic macro syntax");
    }
    if (v != OT_EMPTY) {
      a->as.list.tail = value_syntax(rt, arena, v, offset, depth + 1);
      if (!a->as.list.tail) return NULL;
    }
  } else {
    uint32_t index = oti_constant(rt, v);
    if (index == UINT32_MAX) return NULL;
    a->kind = AST_VALUE;
    a->as.integer = index;
  }
  return a;
}

oti_ast* oti_syntax_value(ot_state* rt, ot_value value, oti_arena* arena) {
  return value_syntax(rt, arena, value, 0, 0);
}

oti_ast* oti_syntax_value_at(ot_state* rt, ot_value value, oti_arena* arena, size_t offset) {
  return value_syntax(rt, arena, value, offset, 0);
}

ot_value oti_read_source(ot_state* rt, const char* source, size_t length) {
  oti_reader reader;
  oti_reader_init(&reader, source, length, OTI_SOURCE_LIMIT);
  oti_ast* form = oti_reader_one(&reader);
  ot_value result = form ? syntax_datum(rt, form, false) : 0;
  if (reader.error) {
    oti_reader_error(rt, &reader);
    result = 0;
  }
  oti_reader_destroy(&reader);
  return result;
}

ot_value oti_read_string(ot_state* rt, ot_value string) {
  if (!oti_kind(string, K_STRING)) return oti_fail_type(rt, "read-string", "a string", string);
  size_t n;
  const char* text = oti_text_bytes(string, &n);
  char* copy = oti_strndup(rt, text, n);
  if (!copy) return 0;
  ot_value result = oti_read_source(rt, copy, n);
  free(copy);
  return result;
}
