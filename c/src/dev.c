/* Primitives for the development server in otium.dev. The socket transport
 * is dev_transport.c; lib/otium/dev.ot handles the protocol and
 * c/src/dev.ot adapts these to the names it uses. */
#include "internal.h"
#include <string.h>
#include <stdlib.h>

/* A string argument as a C string, or NULL after recording an error. */
static const char* dev_path(ot_state* rt, const char* who, ot_value v) {
  if (!oti_kind(v, K_STRING) || memchr(oti_bytes_data(v), 0, oti_bytes_length(v))) {
    oti_type_error(rt, who, "a string without NUL", v);
    return NULL;
  }
  return (const char*)oti_bytes_data(v);
}

static ot_value dev_string(ot_state* rt, const char* text) {
  return oti_text(rt, K_STRING, text, strlen(text));
}

static ot_value dev_integer(ot_state* rt, const char* who, size_t first, intptr_t* out) {
  if (!ot_is_int(rt->stack[first])) return oti_fail_type(rt, who, "an integer", rt->stack[first]);
  *out = ot_to_int(rt->stack[first]);
  return OT_TRUE;
}

BUILTIN(dev_open) {
  const char* path = dev_path(rt, "otium.dev/%open", rt->stack[first]);
  return path ? ot_bool(oti_dev_open(path) == 0) : 0;
}

BUILTIN(dev_close) {
  oti_dev_close();
  return OT_NIL;
}

BUILTIN(dev_poll) {
  intptr_t timeout;
  if (!dev_integer(rt, self->name, first, &timeout)) return 0;
  if (timeout < -1 || timeout > INT32_MAX) return oti_fail(rt, "poll timeout out of range");
  return ot_int(oti_dev_poll((int)timeout));
}

BUILTIN(dev_fds) {
  size_t n = oti_dev_fds(NULL, 0), base = rt->sp;
  int* pairs = n ? malloc(n * sizeof(int)) : NULL;
  if (n && !pairs) return oti_fail(rt, "out of host memory");
  oti_dev_fds(pairs, n);
  for (size_t i = 0; i < n; i++) oti_push(rt, ot_int(pairs[i]));
  free(pairs);
  return oti_pop_array(rt, base);
}

BUILTIN(dev_next) {
  const char* text = oti_dev_next();
  return text ? dev_string(rt, text) : OT_FALSE;
}

BUILTIN(dev_client) { return ot_int(oti_dev_client()); }

BUILTIN(dev_send) {
  if (!ot_is_int(rt->stack[first]))
    return oti_fail_type(rt, "otium.dev/%send", "a client id", rt->stack[first]);
  const char* text = dev_path(rt, "otium.dev/%send", rt->stack[first + 1]);
  if (!text) return 0;
  oti_dev_send((int)ot_to_int(rt->stack[first]), text);
  return OT_NIL;
}

BUILTIN(dev_pid) { return ot_int(oti_dev_pid()); }

BUILTIN(dev_uid) { return ot_int(oti_dev_uid()); }

BUILTIN(dev_private_directory) {
  const char* path = dev_path(rt, "otium.dev/%private-directory!", rt->stack[first]);
  return path ? ot_bool(oti_dev_private_directory(path)) : 0;
}

BUILTIN(dev_realpath) {
  const char* path = dev_path(rt, "otium.dev/%realpath", rt->stack[first]);
  return path ? dev_string(rt, oti_dev_realpath(path)) : 0;
}

/* The same completeness scanner used by the CLI. Bounded input, no evaluation. */
BUILTIN(dev_scan_source) {
  if (!oti_kind(rt->stack[first], K_STRING))
    return oti_fail_type(rt, "otium.dev/%scan-source", "a source string", rt->stack[first]);
  size_t length = oti_bytes_length(rt->stack[first]);
  if (length > 16384) return oti_fail(rt, "REPL input exceeds 16 KiB");
  const char* source = (const char*)oti_bytes_data(rt->stack[first]);
  size_t start = 0, end, error_offset;
  const char* error;
  for (;;) {
    ot_form_status status = ot_scan_form(source, length, start, &end, &error, &error_offset);
    if (status == OT_FORM_END) return OT_TRUE;
    if (status == OT_FORM_INCOMPLETE) return OT_FALSE;
    if (status == OT_FORM_ERROR) return oti_fail(rt, error);
    start = end;
  }
}

/* Compile while in C, then let Otium call the resulting thunk so eval can
 * park. Namespace/import/macro declarations finish during preparation. */
BUILTIN(dev_prepare_in) {
  if (!oti_kind(rt->stack[first], K_SYMBOL))
    return oti_fail_type(rt, "otium.dev/%prepare-in", "a namespace symbol", rt->stack[first]);
  size_t length;
  const char* name = oti_text_bytes(rt->stack[first], &length);
  uint32_t space = oti_namespace(rt, name, length);
  if (space == UINT32_MAX) return 0;
  rt->current_namespace = space;
  int prepared;
  ot_value result = oti_prepare_value(rt, rt->stack[first + 1], &prepared);
  if (!result) return 0;
  rt->stack[first] = ot_int(prepared);
  rt->stack[first + 1] = result;
  return oti_array_from(rt, first, 2);
}

/* Replace a param's default, the value it has outside any with-params. The
 * server sends output printed outside requests to clients this way, since
 * current-output-port's cell in otium.core can't be redefined. */
BUILTIN(dev_set_param_default) {
  if (!oti_kind(rt->stack[first], K_PARAM))
    return oti_fail_type(rt, "otium.dev/%set-param-default!", "a param", rt->stack[first]);
  oti_as_param(rt->stack[first])->value = rt->stack[first + 1];
  return OT_NIL;
}

const oti_builtin_def oti_dev_builtins[] = {
    {"otium.dev/%scan-source", 1, 1, dev_scan_source},
    {"otium.dev/%prepare-in", 2, 2, dev_prepare_in},
    {"otium.dev/%set-param-default!", 2, 2, dev_set_param_default},
    {"otium.dev/%open", 1, 1, dev_open},
    {"otium.dev/%close", 0, 0, dev_close},
    {"otium.dev/%transport-fds", 0, 0, dev_fds},
    {"otium.dev/%transport-poll", 1, 1, dev_poll},
    {"otium.dev/%next", 0, 0, dev_next},
    {"otium.dev/%client", 0, 0, dev_client},
    {"otium.dev/%send", 2, 2, dev_send},
    {"otium.dev/%pid", 0, 0, dev_pid},
    {"otium.dev/%uid", 0, 0, dev_uid},
    {"otium.dev/%private-directory!", 1, 1, dev_private_directory},
    {"otium.dev/%realpath", 1, 1, dev_realpath},
    {0},
};
