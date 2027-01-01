/* Primitives for otium.socket and the development server: stream sockets that
 * never wait. A call that would have to returns nil, and is made again once
 * %wait-fds says the descriptor is ready. One the system refuses returns its
 * errno, negated. */
#include "internal.h"
#include <string.h>

#if defined(OTIUM_FREESTANDING) && !defined(OTIUM_HOST_SOCKETS)
/* Without an operating system there are no sockets. */
BUILTIN(socket_unavailable) {
  return oti_errorf(rt, "%s is not available in this build", self->name) ? OT_NIL : 0;
}

#define SOCKET(name, min, max, ...) {"otium.socket/" name, min, max, socket_unavailable}
#else
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#ifndef OTIUM_FREESTANDING
#include <sys/stat.h>
#include <sys/un.h>
#endif

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

enum { LISTENING = 1, BACKLOG = 32 };

/* A string argument as a C string, or NULL after recording an error. */
static const char* text_argument(ot_state* rt, const oti_builtin_def* self, ot_value v) {
  if (oti_kind(v, K_STRING) && !memchr(oti_bytes_data(v), 0, oti_bytes_length(v)))
    return (const char*)oti_bytes_data(v);
  oti_type_error(rt, self->name, "a string without NUL", v);
  return NULL;
}

static bool fd_argument(ot_state* rt, const oti_builtin_def* self, ot_value v, int* fd) {
  if (!ot_is_int(v) || ot_to_int(v) < 0 || ot_to_int(v) > INT_MAX)
    return oti_type_error(rt, self->name, "a file descriptor", v);
  *fd = (int)ot_to_int(v);
  return true;
}

static bool must_wait(int error) {
  return error == EAGAIN || error == EWOULDBLOCK || error == EINTR;
}

/* Close fd and return the error that made it useless. */
static int give_up(int fd) {
  int error = errno;
  close(fd);
  return -error;
}

#ifdef OTIUM_FREESTANDING
/* A host's sockets, such as lwIP's, have no flags for child processes. */
static bool prepare(int fd) { return fcntl(fd, F_SETFL, O_NONBLOCK) == 0; }
#else
/* /dev/null, for %disconnect. Opened with the first socket, so that closing one
 * needs no descriptor to spare. */
static int nothing = -1;

/* Keep fd from waiting, from being inherited and from raising SIGPIPE. */
static bool prepare(int fd) {
  if (nothing < 0 && (nothing = open("/dev/null", O_RDWR | O_CLOEXEC)) < 0) return false;
#ifdef SO_NOSIGPIPE
  int yes = 1;
  setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
#endif
  return fcntl(fd, F_SETFL, O_NONBLOCK) == 0 && fcntl(fd, F_SETFD, FD_CLOEXEC) == 0;
}

/* Remove a socket file of ours that nothing listens on any more, but never a
 * live server's or anything else. */
static int remove_stale(const char* path, const struct sockaddr_un* address) {
  struct stat st, checked;
  if (lstat(path, &st) != 0) return errno == ENOENT ? 0 : -errno;
  if (!S_ISSOCK(st.st_mode) || st.st_uid != geteuid()) return -EADDRINUSE;
  int probe = socket(AF_UNIX, SOCK_STREAM, 0);
  if (probe < 0) return -errno;
  int connected = connect(probe, (const struct sockaddr*)address, sizeof *address);
  int error = errno;
  close(probe);
  if (connected == 0 || error != ECONNREFUSED) return -EADDRINUSE;
  if (lstat(path, &checked) != 0 || checked.st_dev != st.st_dev || checked.st_ino != st.st_ino)
    return -EADDRINUSE;
  return unlink(path) == 0 ? 0 : -errno;
}
#endif

/* A socket listening on or connecting to an address, or -errno. */
static int open_socket(int family, const struct sockaddr* address, socklen_t size, bool listening) {
  int fd = socket(family, SOCK_STREAM, 0);
  if (fd < 0) return -errno;
  if (!prepare(fd)) return give_up(fd);
  int yes = 1;
  if (family == AF_INET || family == AF_INET6) {
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof yes);
    if (listening) setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
  }
  if (!listening) {
    if (connect(fd, address, size) != 0 && errno != EINPROGRESS && errno != EINTR)
      return give_up(fd);
    return fd;
  }
#ifdef OTIUM_FREESTANDING
  int bound = bind(fd, address, size);
#else
  /* Only this user may connect to a socket file. */
  mode_t mask = umask(0077);
  int bound = bind(fd, address, size);
  umask(mask);
#endif
  if (bound != 0) return give_up(fd);
  if (listen(fd, BACKLOG) != 0) {
    int error = give_up(fd);
#ifndef OTIUM_FREESTANDING
    if (family == AF_UNIX) unlink(((const struct sockaddr_un*)address)->sun_path);
#endif
    return error;
  }
  return fd;
}

static ot_value opened(int fd) { return must_wait(-fd) ? OT_NIL : ot_int(fd); }

#ifdef OTIUM_FREESTANDING
BUILTIN(socket_unix) {
  return oti_errorf(rt, "%s is not available in this build", self->name) ? OT_NIL : 0;
}
#else
/* (%listen-unix path) and (%connect-unix path): a descriptor. */
BUILTIN(socket_unix) {
  const char* path = text_argument(rt, self, rt->stack[first]);
  if (!path) return 0;
  struct sockaddr_un address = {.sun_family = AF_UNIX};
  if (!*path) return ot_int(-ENOENT);
  if (strlen(path) >= sizeof address.sun_path) return ot_int(-ENAMETOOLONG);
  strcpy(address.sun_path, path);
  bool listening = self->op == LISTENING;
  int error = listening ? remove_stale(path, &address) : 0;
  if (error) return ot_int(error);
  return opened(open_socket(AF_UNIX, (struct sockaddr*)&address, sizeof address, listening));
}
#endif

/* (%listen-tcp host port) and (%connect-tcp host port): a descriptor, or #f
 * when host isn't a numeric address. Looking up a name would wait. */
BUILTIN(socket_tcp) {
  const char* host = text_argument(rt, self, rt->stack[first]);
  if (!host) return 0;
  const char* port = text_argument(rt, self, rt->stack[first + 1]);
  if (!port) return 0;
  struct addrinfo hints = {.ai_family = AF_UNSPEC,
                           .ai_socktype = SOCK_STREAM,
                           .ai_flags = AI_NUMERICHOST | AI_NUMERICSERV},
                  *found;
  if (getaddrinfo(host, port, &hints, &found) != 0) return OT_FALSE;
  int fd = open_socket(found->ai_family, found->ai_addr, found->ai_addrlen, self->op == LISTENING);
  freeaddrinfo(found);
  return opened(fd);
}

/* (%connected fd): 0 if connecting worked, once fd is ready for writing. */
BUILTIN(socket_connected) {
  int fd = -1, error = 0;
  socklen_t size = sizeof error;
  if (!fd_argument(rt, self, rt->stack[first], &fd)) return 0;
  if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) != 0) error = errno;
  return ot_int(-error);
}

/* (%accept fd): the descriptor of a client. */
BUILTIN(socket_accept) {
  int fd = -1;
  if (!fd_argument(rt, self, rt->stack[first], &fd)) return 0;
  int client = accept(fd, NULL, NULL);
  /* A client that gave up while it waited is no reason to stop. */
  if (client < 0) return must_wait(errno) || errno == ECONNABORTED ? OT_NIL : ot_int(-errno);
  if (!prepare(client)) return ot_int(give_up(client));
  /* Fails for Unix sockets, which don't delay anything. */
  int yes = 1;
  setsockopt(client, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof yes);
  /* So that one whose computer went to sleep or lost its network is noticed
   * in the end, instead of holding a descriptor for ever. */
  setsockopt(client, SOL_SOCKET, SO_KEEPALIVE, &yes, sizeof yes);
#ifdef OTIUM_FREESTANDING
  /* There are few descriptors here, and two hours is the usual wait. */
  int idle = 30, interval = 10, tries = 3;
  setsockopt(client, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
  setsockopt(client, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof interval);
  setsockopt(client, IPPROTO_TCP, TCP_KEEPCNT, &tries, sizeof tries);
#endif
  return ot_int(client);
}

/* (%receive! fd bytes start end) and (%transmit fd bytes start end): how many
 * bytes went between a socket and bytes, which can be fewer than asked for.
 * Receiving none means that the other end has finished. */
BUILTIN(socket_move) {
  int fd = -1;
  ot_value bytes = rt->stack[first + 1], from = rt->stack[first + 2], to = rt->stack[first + 3];
  if (!fd_argument(rt, self, rt->stack[first], &fd)) return 0;
  if (!oti_kind(bytes, K_BYTEVECTOR)) return oti_fail_type(rt, self->name, "a bytevector", bytes);
  size_t start, end;
  if (!oti_natural(to, &end) || end > oti_bytes_length(bytes))
    return oti_fail_type(rt, self->name, "an end within the bytes", to);
  if (!oti_natural(from, &start) || start >= end)
    return oti_fail_type(rt, self->name, "a start before the end", from);
  unsigned char* p = oti_bytes_data(bytes) + start;
  ssize_t n = self->op ? send(fd, p, end - start, MSG_NOSIGNAL) : recv(fd, p, end - start, 0);
  return n >= 0 ? ot_int(n) : must_wait(errno) ? OT_NIL : ot_int(-errno);
}

BUILTIN(socket_close) {
  int fd = -1;
  if (!fd_argument(rt, self, rt->stack[first], &fd)) return 0;
  close(fd);
  return OT_NIL;
}

/* (%disconnect fd): close the socket but keep its number in use, for threads
 * that still wait for it, by putting /dev/null in its place. That is always
 * ready, so it wakes them. */
BUILTIN(socket_disconnect) {
  int fd = -1;
  if (!fd_argument(rt, self, rt->stack[first], &fd)) return 0;
#ifdef OTIUM_FREESTANDING
  /* This too makes the socket always ready. */
  shutdown(fd, SHUT_RDWR);
#else
  if (dup2(nothing, fd) < 0) return ot_int(-errno);
  fcntl(fd, F_SETFD, FD_CLOEXEC);
#endif
  return OT_NIL;
}

/* (%port fd): the TCP port a socket has on this side, or nil. */
BUILTIN(socket_port) {
  int fd = -1;
  if (!fd_argument(rt, self, rt->stack[first], &fd)) return 0;
  struct sockaddr_storage address;
  socklen_t size = sizeof address;
  if (getsockname(fd, (struct sockaddr*)&address, &size) != 0) return ot_int(-errno);
  if (address.ss_family == AF_INET) return ot_int(ntohs(((struct sockaddr_in*)&address)->sin_port));
  if (address.ss_family == AF_INET6)
    return ot_int(ntohs(((struct sockaddr_in6*)&address)->sin6_port));
  return OT_NIL;
}

/* (%file-id path): a number that tells the file at path from others that have
 * been there, or nil when there is none. */
BUILTIN(socket_file_id) {
  const char* path = text_argument(rt, self, rt->stack[first]);
  if (!path) return 0;
#ifdef OTIUM_FREESTANDING
  return OT_NIL;
#else
  struct stat st;
  if (lstat(path, &st) != 0) return OT_NIL;
  uint64_t id = (uint64_t)st.st_ino ^ (uint64_t)st.st_dev << 40;
  return ot_int((intptr_t)(id & INTPTR_MAX / 4));
#endif
}

/* (%error-text errno) and (%error-reason errno), which is a keyword. */
BUILTIN(socket_error) {
  int error = 0;
  if (!fd_argument(rt, self, rt->stack[first], &error)) return 0;
  if (!self->op) return oti_string(rt, strerror(error));
  return oti_name(rt, K_KEYWORD,
                  error == ECONNREFUSED                           ? ":refused"
                  : error == EADDRINUSE                           ? ":in-use"
                  : error == ENOENT || error == EADDRNOTAVAIL     ? ":not-found"
                  : error == EACCES || error == EPERM             ? ":permission"
                  : error == ECONNRESET || error == EPIPE         ? ":disconnected"
                  : error == EHOSTUNREACH || error == ENETUNREACH ? ":unreachable"
                  : error == ETIMEDOUT                            ? ":timeout"
                                                                  : ":other");
}

#define SOCKET(name, min, max, ...) {"otium.socket/" name, min, max, __VA_ARGS__}
#endif

const oti_builtin_def oti_socket_builtins[] = {
    SOCKET("%listen-unix", 1, 1, socket_unix, .op = LISTENING),
    SOCKET("%connect-unix", 1, 1, socket_unix),
    SOCKET("%listen-tcp", 2, 2, socket_tcp, .op = LISTENING),
    SOCKET("%connect-tcp", 2, 2, socket_tcp),
    SOCKET("%connected", 1, 1, socket_connected),
    SOCKET("%accept", 1, 1, socket_accept),
    SOCKET("%receive!", 4, 4, socket_move),
    SOCKET("%transmit", 4, 4, socket_move, .op = 1),
    SOCKET("%close", 1, 1, socket_close),
    SOCKET("%disconnect", 1, 1, socket_disconnect),
    SOCKET("%port", 1, 1, socket_port),
    SOCKET("%file-id", 1, 1, socket_file_id),
    SOCKET("%error-text", 1, 1, socket_error),
    SOCKET("%error-reason", 1, 1, socket_error, .op = 1),
    {0},
};
