/* Primitives for the development server in otium.dev: its Unix socket, which
 * reads and writes without waiting, and what it asks the system about itself.
 * c/src/dev.ot keeps the clients and their frames, and lib/otium/dev.ot
 * handles the protocol. */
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
/* Without an operating system there is no socket or file system. */
BUILTIN(dev_unavailable) {
  return oti_errorf(rt, "%s is not available in this build", self->name) ? OT_NIL : 0;
}

#define SYSTEM(name, min, max, ...) {"otium.dev/" name, min, max, dev_unavailable}
#else
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <limits.h>

/* The socket this process listens on, which it removes only if the file is
 * still the one it made. */
static struct {
  int fd;
  char path[sizeof(((struct sockaddr_un*)0)->sun_path)];
  dev_t device;
  ino_t inode;
} listener = {.fd = -1};

/* A string argument as a C string, or NULL after recording an error. */
static const char* path_argument(ot_state* rt, const oti_builtin_def* self, ot_value v) {
  if (oti_kind(v, K_STRING) && !memchr(oti_bytes_data(v), 0, oti_bytes_length(v)))
    return (const char*)oti_bytes_data(v);
  oti_type_error(rt, self->name, "a string without NUL", v);
  return NULL;
}

BUILTIN(dev_pid) { return ot_int(getpid()); }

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

/* The path itself when it can't be resolved. */
BUILTIN(dev_realpath) {
  const char* path = path_argument(rt, self, rt->stack[first]);
  if (!path) return 0;
  char resolved[PATH_MAX];
  if (!realpath(path, resolved)) return rt->stack[first];
  return oti_text(rt, K_STRING, resolved, strlen(resolved));
}

static bool nonblocking(int fd) {
  return fcntl(fd, F_SETFL, O_NONBLOCK) == 0 && fcntl(fd, F_SETFD, FD_CLOEXEC) == 0;
}

/* The listening descriptor, or -1. */
static int listen_on(const char* path) {
  if (listener.fd >= 0 || !*path || strlen(path) >= sizeof listener.path) return -1;
  struct sockaddr_un address = {0};
  address.sun_family = AF_UNIX;
  strcpy(address.sun_path, path);
  struct stat st;
  if (lstat(path, &st) == 0) {
    /* Replace a stale socket of ours, but never a live server or anything else. */
    if (!S_ISSOCK(st.st_mode) || st.st_uid != geteuid()) return -1;
    int probe = socket(AF_UNIX, SOCK_STREAM, 0);
    if (probe < 0) return -1;
    int connected = connect(probe, (struct sockaddr*)&address, sizeof address);
    int error = errno;
    close(probe);
    if (connected == 0 || error != ECONNREFUSED) return -1;
    struct stat checked;
    if (lstat(path, &checked) != 0 || checked.st_dev != st.st_dev || checked.st_ino != st.st_ino)
      return -1;
    if (unlink(path) != 0) return -1;
  }
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) return -1;
  mode_t mask = umask(0077);
  int bound = bind(fd, (struct sockaddr*)&address, sizeof address);
  umask(mask);
  if (bound != 0) {
    close(fd);
    return -1;
  }
  if (!nonblocking(fd) || listen(fd, 32) != 0 || lstat(path, &st) != 0) {
    close(fd);
    unlink(path);
    return -1;
  }
  strcpy(listener.path, path);
  listener.device = st.st_dev;
  listener.inode = st.st_ino;
  return listener.fd = fd;
}

/* (%listen path): the descriptor of a new socket at path, or #f. */
BUILTIN(dev_listen) {
  const char* path = path_argument(rt, self, rt->stack[first]);
  if (!path) return 0;
  int fd = listen_on(path);
  return fd < 0 ? OT_FALSE : ot_int(fd);
}

static bool fd_argument(ot_state* rt, const oti_builtin_def* self, size_t first, int* fd) {
  ot_value v = rt->stack[first];
  if (!ot_is_int(v) || ot_to_int(v) < 0 || ot_to_int(v) > INT_MAX)
    return oti_type_error(rt, self->name, "a file descriptor", v);
  *fd = (int)ot_to_int(v);
  return true;
}

BUILTIN(dev_close_socket) {
  int fd;
  if (!fd_argument(rt, self, first, &fd)) return 0;
  close(fd);
  if (fd != listener.fd) return OT_NIL;
  struct stat st;
  if (lstat(listener.path, &st) == 0 && st.st_dev == listener.device && st.st_ino == listener.inode)
    unlink(listener.path);
  listener.fd = -1;
  return OT_NIL;
}

/* (%accept fd): the descriptor of a client that was waiting, or #f. */
BUILTIN(dev_accept) {
  int fd;
  if (!fd_argument(rt, self, first, &fd)) return 0;
  int client = accept(fd, NULL, NULL);
  if (client < 0) return OT_FALSE;
#ifdef SO_NOSIGPIPE
  int yes = 1;
  setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
#endif
  if (nonblocking(client)) return ot_int(client);
  close(client);
  return OT_FALSE;
}

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

/* (%receive! fd bytes start) and (%transmit fd bytes start): move what can be
 * moved now between a socket and the bytes from start on. Returns how many
 * were, 0 when it would have to wait, or #f once the connection is over. */
BUILTIN(dev_transfer) {
  int fd;
  ot_value bytes = rt->stack[first + 1], from = rt->stack[first + 2];
  if (!fd_argument(rt, self, first, &fd)) return 0;
  if (!oti_kind(bytes, K_BYTEVECTOR)) return oti_fail_type(rt, self->name, "a bytevector", bytes);
  size_t length = oti_bytes_length(bytes);
  if (!ot_is_int(from) || ot_to_int(from) < 0 || (size_t)ot_to_int(from) >= length)
    return oti_fail_type(rt, self->name, "an index into the bytes", from);
  unsigned char* p = oti_bytes_data(bytes) + ot_to_int(from);
  length -= (size_t)ot_to_int(from);
  ssize_t n = self->op ? send(fd, p, length, MSG_NOSIGNAL) : recv(fd, p, length, 0);
  if (n > 0) return ot_int(n);
  return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) ? ot_int(0)
                                                                              : OT_FALSE;
}

#define SYSTEM(name, min, max, ...) {"otium.dev/" name, min, max, __VA_ARGS__}
#endif

const oti_builtin_def oti_dev_builtins[] = {
    {"otium.dev/%scan-source", 1, 1, dev_scan_source},
    {"otium.dev/%set-param-default!", 2, 2, dev_set_param_default},
    SYSTEM("%pid", 0, 0, dev_pid),
    SYSTEM("%uid", 0, 0, dev_uid),
    SYSTEM("%private-directory!", 1, 1, dev_private_directory),
    SYSTEM("%realpath", 1, 1, dev_realpath),
    SYSTEM("%listen", 1, 1, dev_listen),
    SYSTEM("%close-socket", 1, 1, dev_close_socket),
    SYSTEM("%accept", 1, 1, dev_accept),
    SYSTEM("%receive!", 3, 3, dev_transfer),
    SYSTEM("%transmit", 3, 3, dev_transfer, .op = 1),
    {0},
};
