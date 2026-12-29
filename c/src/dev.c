/* Primitives for the development server in otium.dev: what it asks the
 * system about itself. Its socket comes from c/src/sockets.c, c/src/dev.ot
 * keeps the clients and their frames, and lib/otium/dev.ot handles the
 * protocol. */
#include "internal.h"
#include <string.h>
#include <stdlib.h>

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

/* Replace a param's default, the value it has outside any with-params. The
 * server sends output printed outside requests to clients this way, since
 * current-output-port's cell in otium.core can't be redefined. */
BUILTIN(dev_set_param_default) {
  if (!oti_kind(rt->stack[first], K_PARAM))
    return oti_fail_type(rt, "otium.dev/%set-param-default!", "a param", rt->stack[first]);
  oti_as_param(rt->stack[first])->value = rt->stack[first + 1];
  return OT_NIL;
}

#ifdef OTIUM_FREESTANDING
/* Without an operating system there is no file system. */
BUILTIN(dev_unavailable) {
  return oti_errorf(rt, "%s is not available in this build", self->name) ? OT_NIL : 0;
}

#define SYSTEM(name, min, max, ...) {"otium.dev/" name, min, max, dev_unavailable}
#else
#include <sys/stat.h>
#include <unistd.h>
#include <errno.h>

/* A string argument as a C string, or NULL after recording an error. */
static const char* path_argument(ot_state* rt, const oti_builtin_def* self, ot_value v) {
  if (oti_kind(v, K_STRING) && !memchr(oti_bytes_data(v), 0, oti_bytes_length(v)))
    return (const char*)oti_bytes_data(v);
  oti_type_error(rt, self->name, "a string without NUL", v);
  return NULL;
}

BUILTIN(dev_uid) { return ot_int((intptr_t)geteuid()); }

/* Make a directory only this user can use, or check that it is one. */
BUILTIN(dev_private_directory) {
  const char* path = path_argument(rt, self, rt->stack[first]);
  if (!path) return 0;
  if (mkdir(path, 0700) != 0 && errno != EEXIST) return OT_FALSE;
  struct stat st;
  return ot_bool(lstat(path, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == geteuid() &&
                 !(st.st_mode & 077));
}

#define SYSTEM(name, min, max, ...) {"otium.dev/" name, min, max, __VA_ARGS__}
#endif

const oti_builtin_def oti_dev_builtins[] = {
    {"otium.dev/%scan-source", 1, 1, dev_scan_source},
    {"otium.dev/%set-param-default!", 2, 2, dev_set_param_default},
    SYSTEM("%uid", 0, 0, dev_uid),
    SYSTEM("%private-directory!", 1, 1, dev_private_directory),
    {0},
};
