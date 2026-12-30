#include "internal.h"
#include <stdlib.h>
#include <string.h>

/* Builtins the compilers (lib/otium/compiler) use to resolve names and
 * source positions, and to install the units they produce: native units in a
 * native process, bytecode units in a VM. */

static bool cell_arg(ot_state* rt, const char* who, ot_value v, uint32_t* cell) {
  if (!ot_is_int(v) || ot_to_int(v) < 0 || (size_t)ot_to_int(v) >= rt->global_count)
    return oti_type_error(rt, who, "a global cell number", v);
  *cell = (uint32_t)ot_to_int(v);
  return true;
}

BUILTIN(codegen_install) {
#ifdef OTIUM_NATIVE
  if (rt->native_mode) return oti_native_install(rt, first);
#else
#endif
  return oti_fail(rt, "%native-install needs a native process");
}

/* The cell a global name resolves to here, created in the current namespace
 * when nothing else matches. */
BUILTIN(codegen_cell) {
  ot_value name = rt->stack[first];
  if (!oti_kind(name, K_SYMBOL)) return oti_fail_type(rt, "%native-cell", "a symbol", name);
  size_t length;
  const char* text = oti_text_bytes(name, &length);
  uint32_t cell = oti_resolve_global(rt, text, length);
  return cell == UINT32_MAX ? 0 : ot_int((intptr_t)cell);
}

/* The name of the builtin a cell holds, when it is that builtin's own cell
 * in otium.core, else #f. Inlined builtins' own cells can't be redefined.
 * Other namespaces' builtins can share a core name. */
BUILTIN(codegen_cell_builtin) {
  uint32_t cell = 0;
  if (!cell_arg(rt, "%native-cell-builtin", rt->stack[first], &cell)) return 0;
  if (rt->global_info[cell].space != 0) return OT_FALSE;
  ot_value v = oti_global_value(rt, cell);
  if ((v & 255) != TAG_BUILTIN) return OT_FALSE;
  unsigned id = (unsigned)(v >> 8);
  if (!oti_builtin_cell(rt, cell, id)) return OT_FALSE;
  const char* name = rt->global_info[cell].name;
  return oti_intern(rt, K_SYMBOL, name, strlen(name));
}

/* (namespace . name) of a cell, as strings, for code written to files. */
BUILTIN(codegen_cell_name) {
  uint32_t cell = 0;
  if (!cell_arg(rt, "%native-cell-name", rt->stack[first], &cell)) return 0;
  size_t base = rt->sp;
  oti_push(rt, oti_string(rt, rt->namespaces[rt->global_info[cell].space]));
  ot_value name = oti_string(rt, rt->global_info[cell].name);
  ot_value space = rt->stack[base];
  rt->sp = base;
  return name && !oti_failed(rt) ? oti_cons(rt, space, name) : 0;
}

BUILTIN(codegen_namespace) { return ot_int((intptr_t)rt->current_namespace); }

BUILTIN(codegen_native_p) { return ot_bool(rt->native_mode); }

/* The source offset a located list carries, or nil. */
BUILTIN(codegen_source_offset) {
  size_t offset;
  return oti_pair_offset(rt->stack[first], &offset) ? ot_int((intptr_t)offset) : OT_NIL;
}

/* Locate a compile error at the user's form. The compiler's own frames are
 * left out of the trace: the error is in the source, not in convert.ot, as
 * the VM compiler reports it. */
static void located_in_source(ot_state* rt, ot_value offset) {
  if (!ot_is_int(offset) || ot_to_int(offset) < 0) return;
  oti_error_at(rt, (size_t)ot_to_int(offset));
  if (rt->error.located) rt->error.traced = true;
}

/* (%compile-error message offset [code]): fail with a compile error located
 * at offset, when it is an integer. code is a diagnostic code string, or the
 * symbol invalid-declaration for a tagged declaration error. */
BUILTIN(codegen_compile_error) {
  ot_value message = rt->stack[first], offset = rt->stack[first + 1];
  if (!oti_kind(message, K_STRING))
    return oti_fail_type(rt, "%compile-error", "a message string", message);
  size_t length;
  const char* text = oti_text_bytes(message, &length);
  char code[32] = "";
  /* The expander raises misplaced or malformed declarations this way. */
  if (count == 3 && oti_kind(rt->stack[first + 2], K_SYMBOL)) {
    bool fresh = !oti_failed(rt);
    oti_tagged_error(rt, "declaration", "invalid-declaration", text, 0, NULL);
    if (fresh) located_in_source(rt, offset);
    return 0;
  }
  if (count == 3 && oti_kind(rt->stack[first + 2], K_STRING)) {
    size_t n;
    const char* c = oti_text_bytes(rt->stack[first + 2], &n);
    if (n < sizeof(code)) {
      memcpy(code, c, n);
      code[n] = 0;
    }
  }
  if (code[0]) oti_coded_errorf(rt, code, "%.*s", (int)length, text);
  else oti_errorf(rt, "%.*s", (int)length, text);
  located_in_source(rt, offset);
  return 0;
}

/* The cell a definition of name binds: in the current namespace, an error
 * when an import has the name, as oti_global. */
BUILTIN(codegen_cell_define) {
  ot_value name = rt->stack[first];
  if (!oti_kind(name, K_SYMBOL)) return oti_fail_type(rt, "%native-cell-define", "a symbol", name);
  size_t length;
  const char* text = oti_text_bytes(name, &length);
  uint32_t cell = oti_global(rt, text, length);
  if (cell != UINT32_MAX) return ot_int((intptr_t)cell);
  if (count == 2) located_in_source(rt, rt->stack[first + 1]);
  return 0;
}

/* (%own-binding name): what name is bound to in the current namespace itself:
 * [value], nil when it isn't, or #f when an import has the name. */
BUILTIN(codegen_own_binding) {
  ot_value name = rt->stack[first];
  if (!oti_kind(name, K_SYMBOL)) return oti_fail_type(rt, self->name, "a symbol", name);
  size_t length;
  const char* text = oti_text_bytes(name, &length);
  if (oti_import_global(rt, text, length) != UINT32_MAX) return OT_FALSE;
  uint32_t cell = oti_global(rt, text, length);
  if (cell == UINT32_MAX) return 0;
  size_t base = rt->sp;
  if (oti_unbound(oti_global_value(rt, cell))) return OT_NIL;
  oti_push(rt, oti_global_value(rt, cell));
  return oti_pop_array(rt, base);
}

/* (%define! name value): define name in the current namespace. */
BUILTIN(codegen_define) {
  ot_value name = rt->stack[first];
  if (!oti_kind(name, K_SYMBOL)) return oti_fail_type(rt, self->name, "a symbol", name);
  size_t length;
  const char* text = oti_text_bytes(name, &length);
  uint32_t cell = oti_global(rt, text, length);
  if (cell == UINT32_MAX || oti_cell_locked(rt, cell)) return 0;
  oti_set_global(rt, cell, rt->stack[first + 1]);
  rt->global_info[cell].defined = 1;
  return rt->stack[first + 1];
}

BUILTIN(codegen_core_cell) {
  uint32_t cell = 0;
  if (!cell_arg(rt, "%native-core-cell?", rt->stack[first], &cell)) return 0;
  return ot_bool(rt->global_info[cell].space == 0);
}

/* Whether otium.core's cells are fixed, so the compiler can rely on them. */
BUILTIN(codegen_core_locked) { return ot_bool(rt->core_locked); }

/* The machine word of a builtin, by name. */
BUILTIN(codegen_builtin) {
  if (!oti_kind(rt->stack[first], K_STRING))
    return oti_fail_type(rt, "%native-builtin", "a name string", rt->stack[first]);
  size_t length;
  int id = oti_builtin_index(oti_text_bytes(rt->stack[first], &length));
  if (id < 0) return oti_fail(rt, "%native-builtin: no such builtin");
  return ot_int((intptr_t)(((ot_value)id << 8) | TAG_BUILTIN));
}

/* Every form in a string, as located data, the way the evaluator reads a
 * file. */
BUILTIN(codegen_read_forms) {
  if (!oti_kind(rt->stack[first], K_STRING))
    return oti_fail_type(rt, "%read-forms", "a string", rt->stack[first]);
  size_t length;
  const char* text = oti_text_bytes(rt->stack[first], &length);
  char local[256];
  char* copy = length < sizeof(local) ? local : oti_strndup(rt, text, length);
  if (!copy) return 0;
  if (copy == local) {
    if (length) memcpy(local, text, length);
    local[length] = 0;
  }
  oti_reader reader;
  oti_reader_init(&reader, copy, length, OTI_SOURCE_LIMIT);
  size_t base = rt->sp;
  bool ok = true;
  oti_ast* form;
  while (ok && (form = oti_reader_next(&reader))) ok = oti_push(rt, oti_ast_datum(rt, form, true));
  if (ok && reader.error) ok = oti_reader_error(rt, &reader);
  oti_reader_destroy(&reader);
  if (copy != local) free(copy);
  return oti_pop_array(rt, base);
}

/* Make a namespace, by name, the current one. */
BUILTIN(codegen_set_namespace) {
  ot_value name = rt->stack[first];
  if (!oti_kind(name, K_SYMBOL) && !oti_kind(name, K_STRING))
    return oti_fail_type(rt, "%set-namespace", "a symbol or string", name);
  size_t length;
  const char* text = oti_text_bytes(name, &length);
  uint32_t space = oti_namespace(rt, text, length);
  if (space == UINT32_MAX) return 0;
  rt->current_namespace = space;
  return OT_NIL;
}

/* A symbol's gensym serial, or 0 for an interned symbol. */
BUILTIN(codegen_symbol_serial) {
  if (!oti_kind(rt->stack[first], K_SYMBOL))
    return oti_fail_type(rt, "%symbol-serial", "a symbol", rt->stack[first]);
  return ot_int((intptr_t)oti_symbol_id(rt->stack[first]));
}

/* Evaluate a form in the current namespace, as at top level. */
BUILTIN(codegen_evaluate) { return oti_eval_value(rt, rt->stack[first]); }

BUILTIN(codegen_expand) { return oti_expand_form(rt, rt->stack[first]); }

BUILTIN(codegen_compile) { return oti_compile_form(rt, rt->stack[first]); }

/* (%at form): evaluation has reached form, which errors without a place of
 * their own are reported at. */
BUILTIN(codegen_at) {
  size_t offset;
  if (oti_pair_offset(rt->stack[first], &offset)) rt->form_offset = offset;
  return OT_NIL;
}

/* The cell of the name at first in the current namespace, which has it. */
static uint32_t own_cell(ot_state* rt, const oti_builtin_def* self, size_t first) {
  ot_value name = rt->stack[first];
  uint32_t cell = oti_kind(name, K_SYMBOL)
                      ? oti_own_global(rt, rt->current_namespace, (const char*)oti_bytes_data(name),
                                       oti_bytes_length(name))
                      : UINT32_MAX;
  if (cell == UINT32_MAX) oti_type_error(rt, self->name, "a name defined here", name);
  return cell;
}

/* (%make-macro! name): make the function name is bound to a macro. */
BUILTIN(codegen_make_macro) {
  uint32_t cell = own_cell(rt, self, first);
  ot_value macro = cell == UINT32_MAX ? 0 : oti_alloc(rt, K_MACRO, 1, 0);
  if (!macro) return 0;
  oti_as_macro(macro)->expander = oti_global_value(rt, cell);
  oti_set_global(rt, cell, macro);
  rt->global_info[cell].macro = 1;
  return OT_NIL;
}

/* (%document! name private? doc) */
BUILTIN(codegen_document) {
  uint32_t cell = own_cell(rt, self, first);
  if (cell == UINT32_MAX) return 0;
  rt->global_info[cell].is_private = oti_truth(rt->stack[first + 1]);
  oti_document(rt, cell, rt->stack[first + 2]);
  return OT_NIL;
}

BUILTIN(codegen_cell_bound) {
  uint32_t cell = 0;
  if (!cell_arg(rt, "%native-cell-bound?", rt->stack[first], &cell)) return 0;
  return ot_bool(!oti_unbound(oti_global_value(rt, cell)));
}

/* --- Bytecode units --------------------------------------------------------
 *
 * The bytecode compiler (lib/otium/compiler/bytecode.ot) makes a unit for
 * each top-level form: [functions literals cells builtins], the form's own
 * function first. A function is [name arity optional rest? locals code
 * captures points]: code has 8 bytes an instruction, op and x then a, b and
 * c little-endian; a capture is index * 4 + local * 2 + boxed; points are pc
 * and source offset pairs. Cells are global numbers. builtins are [literal
 * name] pairs, which make those literals the builtins named. CONST and
 * BR_EQK operands number the unit's literals, CLOSURE operands its
 * functions, and global operands its cells, renumbered here as they're
 * installed. */

/* Item i of an array, or 0. Read through the stack slot each time, since an
 * allocation can move the unit. */
static ot_value bytecode_item(ot_value array, size_t i) {
  if (!oti_kind(array, K_ARRAY) || i >= oti_as_array(array)->length) return 0;
  return oti_as_array_data(oti_as_array(array)->data)->items[i];
}

static size_t bytecode_length(ot_value array) {
  return oti_kind(array, K_ARRAY) ? oti_as_array(array)->length : 0;
}

static bool bytecode_number(ot_value v, uint32_t limit, uint32_t* out) {
  if (!ot_is_int(v) || ot_to_int(v) < 0 || (uintmax_t)ot_to_int(v) > limit) return false;
  *out = (uint32_t)ot_to_int(v);
  return true;
}

static bool bytecode_malformed(ot_state* rt) { return oti_error(rt, "bytecode unit: malformed"); }

/* Numbers the unit's literals, functions and cells have here. */
typedef struct {
  uint32_t *constants, *functions, *cells;
  size_t constant_count, function_count, cell_count;
} oti_unit_map;

static bool bytecode_function(ot_state* rt, ot_value d, oti_function* f, const oti_unit_map* m) {
  ot_value name = bytecode_item(d, 0), code = bytecode_item(d, 5), captures = bytecode_item(d, 6),
           points = bytecode_item(d, 7);
  uint32_t arity, optional, locals;
  if (bytecode_length(d) != 8 || !bytecode_number(bytecode_item(d, 1), UINT16_MAX, &arity) ||
      !bytecode_number(bytecode_item(d, 2), UINT16_MAX, &optional) ||
      !bytecode_number(bytecode_item(d, 4), UINT16_MAX - 1, &locals) ||
      !oti_kind(code, K_BYTEVECTOR) || !oti_bytes_length(code) || oti_bytes_length(code) % 8)
    return bytecode_malformed(rt);
  f->arity = arity;
  f->optional = optional;
  f->rest = oti_truth(bytecode_item(d, 3));
  f->variadic = f->rest || f->optional;
  f->locals = locals;
  if (arity + optional + f->rest > locals) return bytecode_malformed(rt);
  if (oti_kind(name, K_SYMBOL) || oti_kind(name, K_STRING)) {
    size_t length;
    const char* text = oti_text_bytes(name, &length);
    if (!(f->name = oti_strndup(rt, text, length))) return false;
  }
  size_t count = oti_bytes_length(code) / 8;
  if (count > UINT32_MAX || !(f->code = malloc(count * sizeof(oti_instruction))))
    return oti_error(rt, "out of host memory");
  f->count = f->capacity = count;
  const unsigned char* p = oti_bytes_data(code);
  for (size_t i = 0; i < count; i++, p += 8) {
    oti_instruction in = {p[0], p[1], (uint16_t)(p[2] | p[3] << 8), (uint16_t)(p[4] | p[5] << 8),
                          (uint16_t)(p[6] | p[7] << 8)};
    uint32_t bc = oti_instruction_bc(in);
    if (in.op >= OP_UNWIND) return bytecode_malformed(rt);
    if (in.op == OP_CONST || in.op == OP_BR_EQK) {
      if (bc >= m->constant_count) return bytecode_malformed(rt);
      bc = m->constants[bc];
    } else if (in.op == OP_CLOSURE) {
      if (bc >= m->function_count) return bytecode_malformed(rt);
      bc = m->functions[bc];
    } else if (in.op == OP_GLOBAL || in.op == OP_SET_GLOBAL || in.op == OP_DEFINE_GLOBAL ||
               in.op == OP_CALL_GLOBAL || in.op == OP_TAIL_CALL_GLOBAL) {
      if (bc >= m->cell_count) return bytecode_malformed(rt);
      bc = m->cells[bc];
    } else if ((in.op == OP_JUMP || in.op == OP_JFALSE || in.op == OP_JTRUE || in.op == OP_JBOUND ||
                in.op == OP_TRY) &&
               bc >= count)
      return bytecode_malformed(rt);
    in.b = (uint16_t)(bc & 0xffff);
    in.c = (uint16_t)(bc >> 16);
    f->code[i] = in;
  }
  /* Code can't run off its end. */
  unsigned last = f->code[count - 1].op;
  if (last != OP_RETURN && last != OP_RETURN_IMM && last != OP_JUMP && last != OP_TAIL_CALL &&
      last != OP_TAIL_CALL_GLOBAL && last != OP_RAISE)
    return bytecode_malformed(rt);
  size_t capture_count = bytecode_length(captures), point_count = bytecode_length(points) / 2;
  if (capture_count > UINT16_MAX) return bytecode_malformed(rt);
  if (capture_count && !(f->captures = malloc(capture_count * sizeof(oti_capture))))
    return oti_error(rt, "out of host memory");
  f->capture_count = f->capture_capacity = capture_count;
  for (size_t i = 0; i < capture_count; i++) {
    uint32_t v;
    if (!bytecode_number(bytecode_item(captures, i), UINT16_MAX * 4 + 3, &v))
      return bytecode_malformed(rt);
    f->captures[i] = (oti_capture){v >> 2, (v & 2) != 0, (v & 1) != 0};
  }
  if (point_count && !(f->points = malloc(point_count * sizeof(oti_source_point))))
    return oti_error(rt, "out of host memory");
  f->point_count = f->point_capacity = point_count;
  for (size_t i = 0; i < point_count; i++) {
    uint32_t pc, offset;
    if (!bytecode_number(bytecode_item(points, 2 * i), UINT32_MAX - 1, &pc) ||
        !bytecode_number(bytecode_item(points, 2 * i + 1), UINT32_MAX - 1, &offset))
      return bytecode_malformed(rt);
    f->points[i] = (oti_source_point){pc, offset};
  }
  return true;
}

/* The builtin named by a unit, as %native-builtin names them. */
static bool bytecode_builtin(ot_state* rt, ot_value name, ot_value* out) {
  if (!oti_kind(name, K_STRING)) return bytecode_malformed(rt);
  size_t length;
  const char* text = oti_text_bytes(name, &length);
  int id = oti_builtin_index(text);
  if (id < 0) return oti_errorf(rt, "bytecode unit: no builtin %.*s", (int)length, text);
  *out = ((ot_value)id << 8) | TAG_BUILTIN;
  return true;
}

/* The closure that runs the unit in rt->stack[slot]. */
ot_value oti_bytecode_install(ot_state* rt, size_t slot) {
#define UNIT_PART(i) bytecode_item(rt->stack[slot], i)
  oti_unit_map m = {.function_count = bytecode_length(UNIT_PART(0)),
                    .constant_count = bytecode_length(UNIT_PART(1)),
                    .cell_count = bytecode_length(UNIT_PART(2))};
  size_t builtin_count = bytecode_length(UNIT_PART(3)), made = 0;
  if (bytecode_length(rt->stack[slot]) != 4 || !m.function_count) {
    bytecode_malformed(rt);
    return 0;
  }
  uint32_t local_constants[64] = {0}, local_functions[32] = {0}, local_cells[64] = {0};
  m.constants = m.constant_count + 1 <= 64 ? local_constants
                                           : calloc(m.constant_count + 1, sizeof(uint32_t));
  m.functions = m.function_count <= 32 ? local_functions
                                       : calloc(m.function_count, sizeof(uint32_t));
  m.cells = m.cell_count + 1 <= 64 ? local_cells : calloc(m.cell_count + 1, sizeof(uint32_t));
  bool ok = m.constants && m.functions && m.cells;
  if (!ok) oti_error(rt, "out of host memory");
  for (size_t i = 0; ok && i < m.cell_count; i++)
    ok = (bytecode_number(bytecode_item(UNIT_PART(2), i), UINT32_MAX - 1, &m.cells[i]) &&
          m.cells[i] < rt->global_count) ||
         bytecode_malformed(rt);
  for (size_t i = 0; ok && i < m.constant_count; i++)
    ok = (m.constants[i] = oti_literal_constant(rt, bytecode_item(UNIT_PART(1), i))) != UINT32_MAX;
  for (size_t i = 0; ok && i < builtin_count; i++) {
    ot_value pair = bytecode_item(UNIT_PART(3), i), builtin = OT_NIL;
    uint32_t literal;
    ok = bytecode_length(pair) == 2 &&
         bytecode_number(bytecode_item(pair, 0), (uint32_t)m.constant_count, &literal) &&
         literal < m.constant_count;
    if (!ok) bytecode_malformed(rt);
    else
      ok = bytecode_builtin(rt, bytecode_item(pair, 1), &builtin) &&
           (m.constants[literal] = oti_constant(rt, builtin)) != UINT32_MAX;
  }
  for (; ok && made < m.function_count; made++)
    ok = (m.functions[made] = oti_new_function(rt)) != UINT32_MAX;
  for (size_t i = 0; ok && i < m.function_count; i++)
    ok = bytecode_function(rt, bytecode_item(UNIT_PART(0), i), rt->functions[m.functions[i]], &m);
#undef UNIT_PART
  ot_value closure = ok ? oti_alloc_closure(rt, 0) : 0;
  if (closure) oti_closure_set_function(closure, m.functions[0]);
  else
    for (size_t i = 0; i < made; i++) oti_release_function(rt, m.functions[i]);
  if (m.constants != local_constants) free(m.constants);
  if (m.functions != local_functions) free(m.functions);
  if (m.cells != local_cells) free(m.cells);
  return closure;
}

/* (%bytecode-install unit): the closure that runs a unit's form. */
BUILTIN(codegen_bytecode_install) { return oti_bytecode_install(rt, first); }

const oti_builtin_def oti_codegen_builtins[] = {
    {"%bytecode-install", 1, 1, codegen_bytecode_install},
    {"%native-cell-bound?", 1, 1, codegen_cell_bound},
    {"%expand-form", 1, 1, codegen_expand},
    {"%compile-form", 1, 1, codegen_compile},
    {"%at", 1, 1, codegen_at},
    {"%make-macro!", 1, 1, codegen_make_macro},
    {"%document!", 3, 3, codegen_document},
    {"%native-evaluate", 1, 1, codegen_evaluate},
    {"%read-forms", 1, 1, codegen_read_forms},
    {"%set-namespace", 1, 1, codegen_set_namespace},
    {"%symbol-serial", 1, 1, codegen_symbol_serial},
    {"%native-cell-define", 1, 2, codegen_cell_define},
    {"%own-binding", 1, 1, codegen_own_binding},
    {"%define!", 2, 2, codegen_define},
    {"%native-core-cell?", 1, 1, codegen_core_cell},
    {"%core-locked?", 0, 0, codegen_core_locked},
    {"%native-builtin", 1, 1, codegen_builtin},
    {"%native-install", 1, 1, codegen_install},
    {"%native-cell", 1, 1, codegen_cell},
    {"%native-cell-builtin", 1, 1, codegen_cell_builtin},
    {"%native-cell-name", 1, 1, codegen_cell_name},
    {"%native-namespace", 0, 0, codegen_namespace},
    {"%native?", 0, 0, codegen_native_p},
    {"%source-offset", 1, 1, codegen_source_offset},
    {"%compile-error", 2, 3, codegen_compile_error},
    {0},
};
