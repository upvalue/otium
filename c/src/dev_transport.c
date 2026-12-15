/* The development server's socket transport: one process-wide server on a
 * Unix socket, serviced on the interpreter thread. Requests and responses are
 * UTF-8 text framed with a four-byte big-endian length. No managed pointers
 * cross this boundary, and nothing here is thread-safe or reentrant. dev.c
 * turns these into otium.dev primitives. */
#include "internal.h"
#include <string.h>
#include <stdlib.h>

#ifdef OTIUM_FREESTANDING
/* Without an operating system there is no socket or file system: the server
 * can't listen, and the rest answer as for a process with nothing to report. */
int oti_dev_open(const char* path) {
  (void)path;
  return -1;
}

void oti_dev_close(void) {}

size_t oti_dev_fds(int* pairs, size_t capacity) {
  (void)pairs;
  (void)capacity;
  return 0;
}

int oti_dev_poll(int timeout) {
  (void)timeout;
  return 0;
}

const char* oti_dev_next(void) { return NULL; }

int oti_dev_client(void) { return -1; }

void oti_dev_send(int client, const char* text) {
  (void)client;
  (void)text;
}

int oti_dev_uid(void) { return 0; }

int oti_dev_private_directory(const char* path) {
  (void)path;
  return 0;
}

int oti_dev_pid(void) { return 0; }

const char* oti_dev_realpath(const char* path) {
  (void)path;
  return NULL;
}
#else
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <limits.h>

/* The largest frame, in bytes, in either direction. */
#define TRANSPORT_LIMIT (4u * 1024u * 1024u)

typedef struct transport_client {
  int fd, id;
  unsigned char *input, *output;
  size_t used, queued, sent;
  struct transport_client* next;
} transport_client;

typedef struct transport_request {
  int client;
  char* text;
  struct transport_request* next;
} transport_request;

static int transport_listener = -1, transport_serial, transport_last_client;
static transport_client* transport_clients;
static transport_request *transport_head, *transport_tail;
static size_t transport_requests, transport_request_bytes;
static char transport_path[sizeof(((struct sockaddr_un*)0)->sun_path)];
static dev_t transport_device;
static ino_t transport_inode;
static char* transport_last;

int oti_dev_uid(void) { return (int)geteuid(); }

int oti_dev_private_directory(const char* path) {
  if (mkdir(path, 0700) != 0 && errno != EEXIST) return 0;
  struct stat st;
  return lstat(path, &st) == 0 && S_ISDIR(st.st_mode) && st.st_uid == geteuid() &&
         !(st.st_mode & 077);
}

int oti_dev_pid(void) { return (int)getpid(); }

const char* oti_dev_realpath(const char* path) {
  static char resolved[PATH_MAX];
  return realpath(path, resolved) ? resolved : path;
}

static int transport_nonblock(int fd) {
  return fcntl(fd, F_SETFL, O_NONBLOCK) == 0 && fcntl(fd, F_SETFD, FD_CLOEXEC) == 0;
}

static void transport_drop(transport_client* c) {
  close(c->fd);
  c->fd = -1;
}

void oti_dev_close(void) {
  if (transport_listener >= 0) close(transport_listener);
  transport_listener = -1;
  struct stat st;
  if (*transport_path && lstat(transport_path, &st) == 0 && st.st_dev == transport_device &&
      st.st_ino == transport_inode)
    unlink(transport_path);
  *transport_path = 0;
  while (transport_clients) {
    transport_client* next = transport_clients->next;
    close(transport_clients->fd);
    free(transport_clients->input);
    free(transport_clients->output);
    free(transport_clients);
    transport_clients = next;
  }
  while (transport_head) {
    transport_request* next = transport_head->next;
    free(transport_head->text);
    free(transport_head);
    transport_head = next;
  }
  transport_tail = NULL;
  transport_requests = transport_request_bytes = 0;
  free(transport_last);
  transport_last = NULL;
}

int oti_dev_open(const char* path) {
  if (transport_listener >= 0 || !*path || strlen(path) >= sizeof transport_path) return -1;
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
  if (!transport_nonblock(fd) || listen(fd, 32) != 0 || lstat(path, &st) != 0) {
    close(fd);
    unlink(path);
    return -1;
  }
  strcpy(transport_path, path);
  transport_device = st.st_dev;
  transport_inode = st.st_ino;
  transport_listener = fd;
  return 0;
}

static void transport_flush(transport_client* c) {
  while (c->sent < c->queued) {
#ifdef MSG_NOSIGNAL
    ssize_t n = send(c->fd, c->output + c->sent, c->queued - c->sent, MSG_NOSIGNAL);
#else
    ssize_t n = send(c->fd, c->output + c->sent, c->queued - c->sent, 0);
#endif
    if (n < 0 && errno == EINTR) continue;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return;
    if (n <= 0) {
      transport_drop(c);
      return;
    }
    c->sent += (size_t)n;
  }
  free(c->output);
  c->output = NULL;
  c->sent = c->queued = 0;
}

void oti_dev_send(int id, const char* text) {
  size_t n = strlen(text);
  for (transport_client* c = transport_clients; c; c = c->next) {
    if (c->fd < 0 || (id && c->id != id)) continue;
    if (n > TRANSPORT_LIMIT || c->queued + n + 4 > TRANSPORT_LIMIT) {
      transport_drop(c);
      continue;
    }
    unsigned char* p = realloc(c->output, c->queued + n + 4);
    if (!p) {
      transport_drop(c);
      continue;
    }
    c->output = p;
    p += c->queued;
    p[0] = (unsigned char)(n >> 24);
    p[1] = (unsigned char)(n >> 16);
    p[2] = (unsigned char)(n >> 8);
    p[3] = (unsigned char)n;
    memcpy(p + 4, text, n);
    c->queued += n + 4;
    transport_flush(c);
  }
}

size_t oti_dev_fds(int* pairs, size_t capacity) {
  if (transport_listener < 0) return 0;
  if (capacity >= 2) {
    pairs[0] = transport_listener;
    pairs[1] = 1;
  }
  size_t n = 2;
  for (transport_client* c = transport_clients; c; c = c->next) {
    if (c->fd < 0) continue;
    if (n + 2 <= capacity) {
      pairs[n] = c->fd;
      pairs[n + 1] = 1 | (c->queued ? 2 : 0);
    }
    n += 2;
  }
  return n;
}

/* Queue every complete frame in c's input; false if the client must go. */
static bool transport_frames(transport_client* c) {
  unsigned char* p = c->input;
  while (c->used >= 4) {
    size_t len = (size_t)p[0] << 24 | (size_t)p[1] << 16 | (size_t)p[2] << 8 | p[3];
    if (len > TRANSPORT_LIMIT || transport_requests >= 1024) return false;
    if (c->used < len + 4) break;
    if (memchr(p + 4, 0, len) || !oti_utf8_valid(p + 4, len) ||
        transport_request_bytes + len > 4 * TRANSPORT_LIMIT)
      return false;
    transport_request* r = calloc(1, sizeof *r);
    if (!r || !(r->text = malloc(len + 1))) {
      free(r);
      return false;
    }
    memcpy(r->text, p + 4, len);
    r->text[len] = 0;
    r->client = c->id;
    if (transport_tail) transport_tail->next = r;
    else transport_head = r;
    transport_tail = r;
    transport_requests++;
    transport_request_bytes += len;
    c->used -= len + 4;
    memmove(p, p + len + 4, c->used);
  }
  return true;
}

static void transport_accept(void) {
  int fd = accept(transport_listener, NULL, NULL);
  if (fd < 0) return;
#ifdef SO_NOSIGPIPE
  int yes = 1;
  setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
#endif
  transport_client* c = calloc(1, sizeof *c);
  if (!c || !transport_nonblock(fd)) {
    free(c);
    close(fd);
    return;
  }
  c->fd = fd;
  c->id = ++transport_serial;
  c->next = transport_clients;
  transport_clients = c;
}

int oti_dev_poll(int timeout) {
  if (transport_listener < 0) return 0;
  size_t count = 1;
  for (transport_client* c = transport_clients; c; c = c->next) count++;
  struct pollfd* fds = calloc(count, sizeof *fds);
  if (!fds) return transport_head != NULL;
  fds[0] = (struct pollfd){transport_listener, POLLIN, 0};
  size_t i = 1;
  for (transport_client* c = transport_clients; c; c = c->next)
    fds[i++] = (struct pollfd){c->fd, (short)(POLLIN | (c->queued ? POLLOUT : 0)), 0};
  poll(fds, (nfds_t)count, transport_head ? 0 : timeout);
  i = 1;
  for (transport_client* c = transport_clients; c; c = c->next, i++) {
    if (c->fd < 0) continue;
    if (fds[i].revents & POLLOUT) transport_flush(c);
    if (c->fd < 0 || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
    unsigned char buffer[8192];
    ssize_t n = recv(c->fd, buffer, sizeof buffer, 0);
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) continue;
    if (n <= 0 || c->used + (size_t)n > TRANSPORT_LIMIT + 4) {
      transport_drop(c);
      continue;
    }
    unsigned char* p = realloc(c->input, c->used + (size_t)n);
    if (!p) {
      transport_drop(c);
      continue;
    }
    c->input = p;
    memcpy(p + c->used, buffer, (size_t)n);
    c->used += (size_t)n;
    if (!transport_frames(c)) transport_drop(c);
  }
  if (fds[0].revents & POLLIN) transport_accept();
  free(fds);
  transport_client** link = &transport_clients;
  while (*link) {
    transport_client* c = *link;
    if (c->fd >= 0) link = &c->next;
    else {
      *link = c->next;
      free(c->input);
      free(c->output);
      free(c);
    }
  }
  return transport_head != NULL;
}

const char* oti_dev_next(void) {
  free(transport_last);
  transport_last = NULL;
  if (!transport_head) return NULL;
  transport_request* r = transport_head;
  transport_head = r->next;
  if (!transport_head) transport_tail = NULL;
  transport_request_bytes -= strlen(r->text);
  transport_last = r->text;
  transport_last_client = r->client;
  free(r);
  transport_requests--;
  return transport_last;
}

int oti_dev_client(void) { return transport_last_client; }
#endif
