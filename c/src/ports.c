#include "internal.h"
#include <errno.h>
#include <limits.h>
#ifndef OTIUM_FREESTANDING
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>
#elif defined(OTIUM_HOST_SOCKETS)
#include <sys/poll.h>
#endif
#include <stdlib.h>
#include <string.h>

/* buffer holds the port's bytes. transfer is the :read or :write callback of
 * a custom port; name is the port name or file path. kind is 0 for string,
 * 1 for bytevector, 2 for standard, 3 for custom and 4 for file ports. */
typedef struct {
  oti_object_header header;
  ot_value buffer, transfer, flush, close, name, waitq, writer;
  size_t position, length, capacity, offset;
  unsigned kind;
  /* Writes in a row that failed although the fd polled ready; see park_on_fd. */
  unsigned stalls;
  bool input, closed, eof, busy, poll_reads, may_block, socket;
  /* The most one write takes once the fd is ready, and how many bytes the
   * last readiness check still covers. */
  size_t write_chunk, write_room;
  ot_io_host host;
  void* userdata;
  intptr_t handle;
} oti_port_obj;

OTI_LAYOUT(oti_port_obj, 7, position);

/* What a port builtin is about, in its op. */
enum { INPUT = 1, OUTPUT = 2, OPEN = 4, TEXT = 8, ADVANCE = 16 };

#define PORT_BUILTIN(fn)                                                                           \
  static ot_value fn(OTI_UNUSED ot_state* rt, OTI_UNUSED const oti_builtin_def* self,              \
                     OTI_UNUSED size_t first, OTI_UNUSED size_t count, ot_value live[2])

static inline oti_port_obj* port_object(ot_value p) { return OTI_CAST(oti_port_obj, K_PORT, p); }

/* Whether a port call may park; without threads, no call into them. */
static inline bool can_wait(ot_state* rt) { return rt->threads && oti_thread_can_wait(rt); }

void oti_port_repr(oti_out* out, ot_value p) {
  if (port_object(p)->kind == 3 || port_object(p)->kind == 4) {
    oti_puts(out, "#<port ");
    oti_print(NULL, out, port_object(p)->name, true);
    oti_putf(out, " %s>", port_object(p)->input ? "input" : "output");
    return;
  }
  const char* name = port_object(p)->kind == 0     ? "\"string\""
                     : port_object(p)->kind == 1   ? "\"bytevector\""
                     : port_object(p)->handle == 0 ? "stdin"
                     : port_object(p)->handle == 1 ? "stdout"
                                                   : "stderr";
  oti_putf(out, "#<port %s %s>", name, port_object(p)->input ? "input" : "output");
}

#ifndef OTIUM_FREESTANDING
static int fd_open(void* userdata, const char* path, unsigned flags, intptr_t* handle) {
  (void)userdata;
  int mode = flags & OT_IO_WRITE ? O_WRONLY : O_RDONLY;
  if (flags & OT_IO_CREATE) mode |= O_CREAT;
  if (flags & OT_IO_TRUNCATE) mode |= O_TRUNC;
  if (flags & OT_IO_APPEND) mode |= O_APPEND;
  if (flags & OT_IO_EXCLUSIVE) mode |= O_EXCL;
  /* Opening a terminal must not make it this process's controlling terminal. */
  mode |= O_NOCTTY;
  int fd = open(path, mode, 0666);
  if (fd < 0) return errno;
  struct stat st;
  int error = fstat(fd, &st) ? errno : S_ISDIR(st.st_mode) ? EISDIR : 0;
  /* A terminal can report itself writable with less room than a write needs
   * (Linux does, after output processing), so a blocking write could stall
   * every thread. This description is ours alone, so make it non-blocking;
   * transfer() parks on EAGAIN. */
  if (!error && S_ISCHR(st.st_mode) && isatty(fd)) {
    int fl = fcntl(fd, F_GETFL);
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) error = errno;
  }
  if (error) {
    close(fd);
    return error;
  }
  *handle = fd;
  return 0;
}

static long fd_read(void* userdata, intptr_t handle, uint8_t* bytes, size_t length) {
  (void)userdata;
  ssize_t n = read((int)handle, bytes, length);
  return n < 0 ? -errno : (long)n;
}

static long fd_write(void* userdata, intptr_t handle, const uint8_t* bytes, size_t length) {
  (void)userdata;
  ssize_t n = write((int)handle, bytes, length);
  return n < 0 ? -errno : (long)n;
}

static int fd_close(void* userdata, intptr_t handle) {
  (void)userdata;
  return close((int)handle) ? errno : 0;
}

#else
/* Without an operating system the host must install an I/O host; until then
 * every call fails. */
static int fd_open(void* userdata, const char* path, unsigned flags, intptr_t* handle) {
  (void)userdata;
  (void)path;
  (void)flags;
  (void)handle;
  return ENOSYS;
}

static long fd_read(void* userdata, intptr_t handle, uint8_t* bytes, size_t length) {
  (void)userdata;
  (void)handle;
  (void)bytes;
  (void)length;
  return -ENOSYS;
}

static long fd_write(void* userdata, intptr_t handle, const uint8_t* bytes, size_t length) {
  (void)userdata;
  (void)handle;
  (void)bytes;
  (void)length;
  return -ENOSYS;
}

static int fd_close(void* userdata, intptr_t handle) {
  (void)userdata;
  (void)handle;
  return 0;
}
#endif

static const ot_io_host fd_host = {fd_open, fd_read, fd_write, fd_close, NULL};

bool ot_set_io_host(ot_state* rt, const ot_io_host* host, void* userdata) {
  if (!oti_host_entry(rt)) return false;
  if (host && (!host->open || !host->read || !host->write || !host->close))
    return oti_error(rt, "I/O host requires open, read, write and close callbacks");
  rt->io_host = host ? *host : fd_host;
  rt->io_host_set = host != NULL;
  rt->io_userdata = host ? userdata : NULL;
  return true;
}

static void port_host(ot_state* rt, ot_value port) {
  port_object(port)->host = rt->io_host_set ? rt->io_host : fd_host;
  port_object(port)->userdata = rt->io_host_set ? rt->io_userdata : NULL;
}

/* Regular files never wait, so they keep their direct path, as does output
 * to other character devices than terminals, such as /dev/null. Pipes and
 * terminals wait on the signal pipe as well, closing the check-before-read
 * interrupt race. After readiness a pipe or terminal takes PIPE_BUF bytes
 * without blocking (a stalled terminal, or another process writing the same
 * pipe, can still hold it briefly), and small writes share that one check.
 * Sockets take MSG_DONTWAIT transfers instead, other kinds a byte at a time. */
static void port_readiness(ot_value port) {
#ifndef OTIUM_FREESTANDING
  oti_port_obj* p = port_object(port);
  if (p->host.read == fd_read && p->host.write == fd_write) {
    struct stat st;
    if (!fstat((int)p->handle, &st)) {
      bool regular = S_ISREG(st.st_mode), terminal = S_ISCHR(st.st_mode) && isatty((int)p->handle),
           device = S_ISCHR(st.st_mode) && !terminal && !p->input;
      p->may_block = !regular && !device;
      p->poll_reads = p->input && !regular;
      p->socket = S_ISSOCK(st.st_mode);
      p->write_chunk = regular || device || p->socket     ? SIZE_MAX
                       : S_ISFIFO(st.st_mode) || terminal ? PIPE_BUF
                                                          : 1;
#ifdef __EMSCRIPTEN__
      /* Emscripten can't poll most streams, and a WASM process has no
       * interrupts or other threads to wait for, so transfers just block. */
      p->may_block = p->poll_reads = false;
#endif
    }
  }
#else
  (void)port;
#endif
}

static void host_begin(ot_state* rt, ot_value port) {
  rt->host_io_active = true;
  oti_heap_set_ready(&rt->heap, rt->heap.used);
  port_object(port)->busy = true;
}

static bool host_end(ot_state* rt, ot_value port) {
  rt->host_io_active = false;
  port_object(port)->busy = false;
  if (!rt->host_io_reentry) return true;
  rt->host_io_reentry = false;
  return oti_error(rt, "host I/O callback cannot reenter Otium");
}

static bool register_port(ot_state* rt, ot_value p) {
  if (!oti_grow(rt, (void**)&rt->open_ports, &rt->open_port_capacity, rt->open_port_count + 1,
                sizeof(ot_value)))
    return false;
  rt->open_port_roots.slots = rt->open_ports;
  rt->open_ports[rt->open_port_count++] = p;
  rt->open_port_roots.count = rt->open_port_count;
  return true;
}

static void unregister_port(ot_state* rt, ot_value p) {
  for (size_t i = 0; i < rt->open_port_count; i++)
    if (rt->open_ports[i] == p) {
      memmove(rt->open_ports + i, rt->open_ports + i + 1,
              (rt->open_port_count - i - 1) * sizeof(ot_value));
      rt->open_port_roots.count = --rt->open_port_count;
      return;
    }
}

static bool callable(ot_value v) {
  return oti_procedure(v) || oti_primitive_value(v) || oti_kind(v, K_MACRO);
}

/* The caller roots *port, and function is one of its callbacks. Never retain
 * the port object pointer across a callback. */
static ot_value callback(ot_state* rt, ot_value* port, ot_value function, bool bytes, size_t start,
                         size_t end) {
  if (function == OT_NIL) return OT_NIL;
  if (port_object(*port)->busy) return oti_fail(rt, "port callback reentry");
  size_t base = rt->sp;
  oti_push(rt, function);
  if (bytes) {
    oti_push(rt, port_object(*port)->buffer);
    oti_push(rt, ot_int((intptr_t)start));
    oti_push(rt, ot_int((intptr_t)end));
  }
  ot_value args = oti_pop_list(rt, base + 1), result = 0;
  rt->sp = base;
  if (args) {
    port_object(*port)->busy = true;
    result = oti_call_list(rt, rt->stack[base], args);
    port_object(*port)->busy = false;
  }
  return result;
}

static void host_error(ot_state* rt, ot_value* port, const char* op, int error) {
  if (!ot_poll_interrupt(rt)) return;
  if (port_object(*port)->kind == 4)
    oti_file_error(rt, op, port_object(*port)->name, error ? error : EIO);
  else oti_io_error(rt, ":other");
}

#ifndef OTIUM_FREESTANDING
/* Park the calling thread until the port's fd is ready, or with stalled for a
 * moment instead; the call retries. A writer parked partway through owns the
 * port's output until it finishes. */
static long park_on_fd(ot_state* rt, ot_value* port, bool writing, bool stalled) {
  if (port_object(*port)->waitq == OT_NIL) {
    ot_value queue = oti_thread_make_waitq(rt);
    if (!queue) return -1;
    port_object(*port)->waitq = queue;
  }
  if (writing && port_object(*port)->writer == OT_NIL)
    port_object(*port)->writer = oti_thread_current(rt);
  /* A Linux terminal can poll ready while a write still fails for want of
   * buffer space, so waiting on the fd would spin. Back off instead, from 1 ms
   * doubling to 32 ms, until a transfer succeeds. */
  if (stalled) {
    unsigned stalls = port_object(*port)->stalls++;
    uint64_t delay = 1000000u << (stalls < 5 ? stalls : 5);
    oti_thread_io_wait(rt, port_object(*port)->waitq, -1, writing, delay);
  } else {
    oti_thread_io_wait(rt, port_object(*port)->waitq, (int)port_object(*port)->handle, writing, 0);
  }
  return -1;
}

/* A socket transfer that never blocks: a count, or -errno, with -EAGAIN
 * when it would block; LONG_MIN when the runtime failed. */
static long socket_transfer(ot_state* rt, ot_value* port, bool writing, size_t start,
                            size_t length) {
  oti_port_obj* p = port_object(*port);
  unsigned char* bytes = oti_bytes_data(p->buffer) + start;
  host_begin(rt, *port);
  ssize_t n = writing ? send((int)p->handle, bytes, length, MSG_DONTWAIT)
                      : recv((int)p->handle, bytes, length, MSG_DONTWAIT);
  int error = n < 0 ? errno : 0;
  if (!host_end(rt, *port)) return LONG_MIN;
  if (n >= 0) return (long)n;
  return error == EWOULDBLOCK ? -EAGAIN : -error;
}
#endif

static long transfer(ot_state* rt, ot_value* port, bool writing, size_t start, size_t length) {
  /* A blocking read is a safe place to run an interrupt handler; a write may
   * be partway through the buffer. */
  bool (*interrupt_poll)(ot_state*) = writing ? ot_poll_interrupt : oti_interrupt_point;
  for (;;) {
    if (!interrupt_poll(rt)) return -1;
#ifndef OTIUM_FREESTANDING
    bool waits =
        port_object(*port)->may_block && port_object(*port)->host.read == fd_read && can_wait(rt);
    if (waits && port_object(*port)->socket) {
      /* Try first: MSG_DONTWAIT leaves the shared file flags alone. */
      long n = socket_transfer(rt, port, writing, start, length);
      if (n == LONG_MIN) return -1;
      if (n == -EAGAIN) return park_on_fd(rt, port, writing, false);
      if (n == -EINTR) continue;
      if (n < 0) {
        host_error(rt, port, writing ? "write" : "read", n < -INT_MAX ? EIO : (int)-n);
        return -1;
      }
      if (writing && !n) {
        oti_error(rt, "invalid host write count");
        return -1;
      }
      return n;
    }
    if (waits && writing && length > port_object(*port)->write_chunk)
      length = port_object(*port)->write_chunk;
    bool ready = false;
    if (waits && !(writing && length <= port_object(*port)->write_room)) {
      struct pollfd fd = {.fd = (int)port_object(*port)->handle,
                          .events = writing ? POLLOUT : POLLIN};
      int polled = poll(&fd, 1, 0);
      if (polled < 0 && errno != EINTR) {
        host_error(rt, port, writing ? "write" : "read", errno);
        return -1;
      }
      if (polled <= 0) return park_on_fd(rt, port, writing, false);
      if (writing) port_object(*port)->write_room = port_object(*port)->write_chunk;
      ready = true;
    }
    /* Input known to be ready can't block, so there is no race to close. */
    if (!writing && !ready && port_object(*port)->poll_reads) {
      struct pollfd fds[] = {{.fd = (int)port_object(*port)->handle, .events = POLLIN},
                             {.fd = rt->wake_pipe[0], .events = POLLIN}};
      int polled = poll(fds, 2, -1);
      if (fds[1].revents) oti_drain_wake(rt);
      if (!oti_interrupt_point(rt)) return -1;
      if (polled < 0 && errno != EINTR) {
        host_error(rt, port, "read", errno);
        return -1;
      }
      if (polled <= 0 || !fds[0].revents) continue;
    }
#endif
    oti_port_obj* p = port_object(*port);
    unsigned char* bytes = oti_bytes_data(port_object(*port)->buffer) + start;
    host_begin(rt, *port);
    long n = writing ? p->host.write(p->userdata, p->handle, bytes, length)
                     : p->host.read(p->userdata, p->handle, bytes, length);
    if (!host_end(rt, *port)) return -1;
    if (n == -EAGAIN || n == -EWOULDBLOCK) {
#ifndef OTIUM_FREESTANDING
      if (can_wait(rt)) return park_on_fd(rt, port, writing, true);
      /* A non-blocking descriptor where this thread can't park: wait here. */
      struct pollfd fd = {.fd = (int)port_object(*port)->handle,
                          .events = writing ? POLLOUT : POLLIN};
      if (poll(&fd, 1, -1) >= 0 || errno == EINTR) continue;
#endif
    }
    if (n == -EINTR) {
      if (!interrupt_poll(rt)) return -1;
      continue;
    }
    if (n < 0) {
      host_error(rt, port, writing ? "write" : "read", n < -INT_MAX ? EIO : (int)-n);
      return -1;
    }
    if ((size_t)n > length || (writing && !n)) {
      oti_error(rt, writing ? "invalid host write count" : "invalid host read count");
      return -1;
    }
    p = port_object(*port);
    p->stalls = 0;
    if (writing) p->write_room = p->write_room > (size_t)n ? p->write_room - (size_t)n : 0;
    return n;
  }
}

/* Output is owned only by a writer parked partway through a call (see
 * park_on_fd): a call that never parks can't be interleaved, since nothing
 * preempts a builtin. Other writers wait for the owner to finish. */
static bool write_lock(ot_state* rt, ot_value* port) {
  oti_port_obj* p = port_object(*port);
  if (p->writer == OT_NIL || p->writer == oti_thread_current(rt)) return true;
  if (!can_wait(rt)) return oti_error(rt, "output port is owned by another thread");
  oti_thread_io_wait(rt, p->waitq, -1, false, 0);
  return false;
}

static void write_unlock(ot_state* rt, ot_value port, bool failed) {
  if (!oti_kind(port, K_PORT)) return;
  oti_port_obj* p = port_object(port);
  bool pending = rt->pending_output == port;
  if (pending) rt->pending_output = OT_NIL;
  /* A failed call drops only its own unwritten bytes; the rest of the buffer
   * belongs to calls that completed. */
  if (failed && pending) p->offset = p->length = 0;
  if (p->writer == OT_NIL || p->writer != oti_thread_current(rt)) return;
  p->writer = OT_NIL;
  oti_thread_io_wake(rt, p->waitq);
}

void oti_ports_abandon(ot_state* rt, ot_value owner) {
  for (size_t i = 0; i < rt->open_port_count; i++) {
    oti_port_obj* p = port_object(rt->open_ports[i]);
    if (p->writer != owner) continue;
    p->writer = OT_NIL;
    if (rt->pending_output == rt->open_ports[i]) p->offset = p->length = 0;
    oti_thread_io_wake(rt, p->waitq);
  }
  rt->pending_output = OT_NIL;
}

static bool flush(ot_state* rt, ot_value* port) {
  if (port_object(*port)->kind < 2) return true;
  if (!write_lock(rt, port)) return false;
  while (port_object(*port)->offset < port_object(*port)->length) {
    size_t left = port_object(*port)->length - port_object(*port)->offset;
    size_t written;
    if (port_object(*port)->kind == 3) {
      ot_value n = callback(rt, port, port_object(*port)->transfer, true,
                            port_object(*port)->offset, port_object(*port)->length);
      if (!n) return false;
      if (!oti_natural(n, &written) || !written || written > left)
        return oti_error(rt, "invalid custom port write count");
    } else {
      long n = transfer(rt, port, true, port_object(*port)->offset, left);
      if (n < 0) return false;
      written = (size_t)n;
    }
    port_object(*port)->offset += written;
  }
  port_object(*port)->offset = port_object(*port)->length = 0;
  if (port_object(*port)->kind == 3)
    return callback(rt, port, port_object(*port)->flush, false, 0, 0) != 0;
  oti_port_obj* p = port_object(*port);
  if (p->host.flush) {
    host_begin(rt, *port);
    int error = p->host.flush(p->userdata, p->handle);
    if (!host_end(rt, *port)) return false;
    if (error) {
      host_error(rt, port, "flush-output-port", error);
      return false;
    }
  }
  return true;
}

PORT_BUILTIN(make_custom) {
  bool input = self->op & INPUT;
  ot_value* port = &live[0];
  if (!oti_kind(rt->stack[first], K_STRING) || !oti_kind(rt->stack[first + 1], K_TABLE))
    return oti_fail(rt, "custom port needs a name and callback table");
  ot_value callbacks[] = {OT_NIL, OT_NIL, OT_NIL};
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, callbacks, 3);
  const char* names[] = {input ? ":read" : ":write", ":flush", ":close"};
  bool ok = true;
  for (size_t i = 0; i < 3; i++) {
    ot_value key = oti_intern(rt, K_KEYWORD, names[i], strlen(names[i]));
    if (!key) {
      ok = false;
      break;
    }
    callbacks[i] = oti_table_get(rt, rt->stack[first + 1], key, OT_NIL);
    if (!callbacks[i]) {
      ok = false;
      break;
    }
    if ((!i || callbacks[i] != OT_NIL) && !callable(callbacks[i])) {
      oti_fail(rt, "invalid custom port callback");
      ok = false;
      break;
    }
  }
  if (ok) {
    *port = oti_alloc(rt, K_PORT, 7, OTI_BYTES(oti_port_obj, 7));
    ok = *port != 0;
    if (ok) {
      port_object(*port)->input = input;
      port_object(*port)->kind = 3;
      port_object(*port)->capacity = 4096;
      port_object(*port)->transfer = callbacks[0];
      port_object(*port)->flush = callbacks[1];
      port_object(*port)->close = callbacks[2];
      port_object(*port)->name = rt->stack[first];
      ot_value buffer = oti_bytes_new(rt, 4096);
      ok = buffer != 0;
      if (ok) {
        port_object(*port)->buffer = buffer;
        ok = register_port(rt, *port);
      }
    }
  }
  oti_roots_pop(&rt->heap, &roots);
  return ok ? *port : 0;
}

PORT_BUILTIN(open_file) {
  bool input = self->op & INPUT;
  ot_value* port = &live[0];
  if (!oti_kind(rt->stack[first], K_STRING) ||
      (count == 2 && !oti_kind(rt->stack[first + 1], K_TABLE)))
    return oti_fail(rt, "file port needs a path and optional options table");
  size_t size = 4096;
  unsigned flags = input ? OT_IO_READ : OT_IO_WRITE | OT_IO_CREATE | OT_IO_TRUNCATE;
  if (count == 2) {
    ot_value key = oti_intern(rt, K_KEYWORD, ":buffer-size", 12);
    if (!key) return 0;
    ot_value option = oti_table_get(rt, rt->stack[first + 1], key, OT_NIL);
    if (!option) return 0;
    if (option != OT_NIL && (!oti_natural(option, &size) || !size))
      return oti_fail(rt, "invalid port buffer size");
    if (!input) {
      key = oti_intern(rt, K_KEYWORD, ":if-exists", 10);
      if (!key) return 0;
      option = oti_table_get(rt, rt->stack[first + 1], key, OT_NIL);
      if (!option) return 0;
      if (option != OT_NIL) {
        if (!oti_kind(option, K_KEYWORD)) return oti_fail(rt, "invalid if-exists option");
        const char* name = (char*)oti_bytes_data(option);
        if (!strcmp(name, ":append")) {
          flags = OT_IO_WRITE | OT_IO_CREATE | OT_IO_APPEND;
        } else if (!strcmp(name, ":error")) flags = OT_IO_WRITE | OT_IO_CREATE | OT_IO_EXCLUSIVE;
        else if (strcmp(name, ":truncate")) return oti_fail(rt, "invalid if-exists option");
      }
    }
  }
  if (size < 4) size = 4;
  size_t length = oti_bytes_length(rt->stack[first]);
  if (memchr(oti_bytes_data(rt->stack[first]), 0, length))
    return oti_fail(rt, "file path contains NUL");
  *port = oti_alloc(rt, K_PORT, 7, OTI_BYTES(oti_port_obj, 7));
  if (!*port) return 0;
  port_object(*port)->name = rt->stack[first];
  ot_value buffer = oti_bytes_new(rt, size);
  if (!buffer) return 0;
  port_object(*port)->buffer = buffer;
  port_object(*port)->kind = 4;
  port_object(*port)->input = input;
  port_object(*port)->capacity = size;
  port_host(rt, *port);
  oti_port_obj* p = port_object(*port);
  host_begin(rt, *port);
  int error =
      p->host.open(p->userdata, (char*)oti_bytes_data(port_object(*port)->name), flags, &p->handle);
  bool entered = host_end(rt, *port);
  if (error) {
    if (!entered) return 0;
    return oti_file_error(rt, self->name, port_object(*port)->name, error);
  }
  port_readiness(*port);
  if (!entered || !register_port(rt, *port)) {
    host_begin(rt, *port);
    p->host.close(p->userdata, p->handle);
    host_end(rt, *port);
    port_object(*port)->closed = true;
    return 0;
  }
  return *port;
}

/* Destruction invokes no Otium code. Native hosts may drain buffered output;
 * failures are ignored here, so embedders should call ot_flush_ports first. */
void oti_ports_destroy(ot_state* rt) {
  for (size_t i = 0; i < rt->open_port_count; i++) {
    ot_value port = rt->open_ports[i];
    oti_port_obj* p = port_object(port);
    if ((p->kind != 2 && p->kind != 4) || p->closed) continue;
    /* Destruction cancels parked calls. Draining an unfinished writer here
     * could keep process-wide interruption blocked on a full pipe. */
    if (p->writer != OT_NIL) p->offset = p->length = 0;
    host_begin(rt, port);
    if (!p->input) {
      while (p->offset < p->length) {
        size_t left = p->length - p->offset;
        long n = p->host.write(p->userdata, p->handle,
                               oti_bytes_data(port_object(port)->buffer) + p->offset, left);
        if (n <= 0 || (size_t)n > left) break;
        p->offset += (size_t)n;
      }
      if (p->host.flush) p->host.flush(p->userdata, p->handle);
    }
    if (p->kind == 4) p->host.close(p->userdata, p->handle);
    host_end(rt, port);
    p->closed = true;
  }
}

static ot_value standard(ot_state* rt, unsigned which) {
  if (rt->standard_ports[which] == OT_NIL) {
    ot_value p = oti_alloc(rt, K_PORT, 7, OTI_BYTES(oti_port_obj, 7));
    if (!p) return 0;
    oti_roots roots;
    oti_roots_push(&rt->heap, &roots, &p, 1);
    port_object(p)->kind = 2;
    port_object(p)->input = which == 0;
    port_object(p)->handle = (intptr_t)which;
    port_object(p)->capacity = 4096;
    port_host(rt, p);
    port_readiness(p);
    ot_value buffer = oti_bytes_new(rt, 4096);
    bool ok = buffer != 0;
    if (ok) {
      port_object(p)->buffer = buffer;
      ok = register_port(rt, p);
    }
    if (ok) rt->standard_ports[which] = p;
    oti_roots_pop(&rt->heap, &roots);
    if (!ok) return 0;
  }
  return rt->standard_ports[which];
}

static ot_value current_port(ot_state* rt, unsigned which) {
  const char* name = which == 0   ? "current-input-port"
                     : which == 1 ? "current-output-port"
                                  : "current-error-port";
  uint32_t index = oti_binding_global(rt, 0, name, strlen(name), false);
  if (index == UINT32_MAX || oti_unbound(oti_global_value(rt, index))) return standard(rt, which);
  ot_value p = oti_global_value(rt, index);
  if (!oti_kind(p, K_PARAM)) return oti_fail(rt, "current port binding must be a param");
  return oti_param_call(rt, p, 0);
}

static bool check(ot_state* rt, const char* who, ot_value p, bool input) {
  if (!oti_kind(p, K_PORT) || port_object(p)->input != input)
    return oti_type_error(rt, who, input ? "an input port" : "an output port", p);
  if (port_object(p)->busy) return oti_error(rt, "port callback reentry");
  if (port_object(p)->closed) {
    oti_io_error(rt, ":closed");
    return false;
  }
  return true;
}

/* A custom port's :read has no bytes yet and returned request: [fd :read] or
 * [fd :write], maybe followed by seconds or nil. Wait until the descriptor is
 * ready or the time is up. True when :read can be called again now; false when the
 * thread parked, to dispatch the whole call again, or on an error. */
static bool custom_wait(ot_state* rt, ot_value* port, ot_value request) {
#if defined(OTIUM_FREESTANDING) && !defined(OTIUM_HOST_SOCKETS)
  (void)port, (void)request;
  return oti_error(rt, "custom ports can't wait for descriptors here");
#else
  size_t n = oti_as_array(request)->length;
  ot_value* items = oti_as_array_data(oti_as_array(request)->data)->items;
  size_t length = 0;
  const char* event =
      (n == 2 || n == 3) && oti_kind(items[1], K_KEYWORD) ? oti_text_bytes(items[1], &length) : "";
  bool writing = length == 6 && !memcmp(event, ":write", 6);
  if ((!writing && !(length == 5 && !memcmp(event, ":read", 5))) || !ot_is_int(items[0]) ||
      ot_to_int(items[0]) < 0 || ot_to_int(items[0]) > INT_MAX)
    return oti_error(rt, "a custom port waits with [fd :read] or [fd :write], and maybe seconds");
  int fd = (int)ot_to_int(items[0]);
  /* In nanoseconds, or 0 for no limit. */
  uint64_t left = 0;
  if (n == 3 && items[2] != OT_NIL) {
    double seconds;
    if (!oti_number(rt, "custom port", items[2], &seconds)) return false;
    left = seconds > 1e9 ? (uint64_t)1e18 : seconds > 0 ? (uint64_t)(seconds * 1e9) + 1 : 1;
  }
  if (can_wait(rt)) {
    if (port_object(*port)->waitq == OT_NIL) {
      ot_value queue = oti_thread_make_waitq(rt);
      if (!queue) return false;
      port_object(*port)->waitq = queue;
    }
    oti_thread_io_wait(rt, port_object(*port)->waitq, fd, writing, left);
    return false;
  }
  /* The thread can't be switched, so the process waits, in short slices to
   * notice an interrupt. */
  struct pollfd wait = {.fd = fd, .events = writing ? POLLOUT : POLLIN};
  for (;;) {
    if (!oti_interrupt_point(rt)) return false;
    uint64_t step = left && left < 10000000u ? left : 10000000u;
    int polled = poll(&wait, 1, (int)((step + 999999u) / 1000000u));
    if (polled > 0) return true;
    if (polled < 0 && errno != EINTR) return oti_error(rt, "fd poll failed");
    if (left && !(left -= step)) return true;
  }
#endif
}

static int peek(ot_state* rt, ot_value* port, size_t ahead) {
  oti_port_obj* s = port_object(*port);
  if (s->kind < 2)
    return ahead < s->length - s->position
               ? oti_bytes_data(port_object(*port)->buffer)[s->position + ahead]
               : -1;
  while (port_object(*port)->length - port_object(*port)->offset <= ahead) {
    s = port_object(*port);
    if (s->eof) return -1;
    size_t remaining = s->length - s->offset;
    unsigned char* data = oti_bytes_data(port_object(*port)->buffer);
    memmove(data, data + s->offset, remaining);
    s->offset = 0;
    s->length = remaining;
    if (remaining == s->capacity) {
      if (s->capacity > SIZE_MAX / 2) {
        oti_error(rt, "port input too large");
        return -2;
      }
      size_t capacity = s->capacity * 2;
      ot_value buffer = oti_bytes_new(rt, capacity);
      if (!buffer) return -2;
      s = port_object(*port);
      memcpy(oti_bytes_data(buffer), oti_bytes_data(s->buffer), remaining);
      s->buffer = buffer;
      s->capacity = capacity;
    }
    size_t available = s->capacity - remaining, n;
    if (s->kind == 3) {
      ot_value result = callback(rt, port, s->transfer, true, remaining, s->capacity);
      if (!result) return -2;
      if (result == OT_EOF) {
        port_object(*port)->eof = true;
        return -1;
      }
      if (oti_kind(result, K_ARRAY)) {
        if (!custom_wait(rt, port, result)) return -2;
        continue;
      }
      if (!oti_natural(result, &n) || !n || n > available) {
        oti_fail(rt, "invalid custom port read count");
        return -2;
      }
    } else {
      long result = transfer(rt, port, false, remaining, available);
      if (result < 0) return -2;
      if (!result) {
        port_object(*port)->eof = true;
        return -1;
      }
      n = (size_t)result;
    }
    port_object(*port)->length += n;
  }
  return oti_bytes_data(port_object(*port)->buffer)[port_object(*port)->offset + ahead];
}

static void consume(ot_value p, size_t n) {
  oti_port_obj* s = port_object(p);
  s->position += n;
  if (s->kind >= 2) s->offset += n;
}

/* Raise a decode error at offset ahead from the read point. Reads are only
 * transactional where the thread can park; elsewhere the bytes before the
 * invalid one are consumed, as they always were. */
static ot_value decode_failure(ot_state* rt, ot_value port, size_t ahead) {
  size_t position = port_object(port)->position + ahead;
  if (!can_wait(rt)) consume(port, ahead);
  return oti_decode_error(rt, position);
}

static int port_character(ot_state* rt, ot_value* port, size_t ahead, uint32_t* cp, size_t* width) {
  int first = peek(rt, port, ahead);
  if (first < 0) return first;
  unsigned char bytes[4];
  bytes[0] = (unsigned char)first;
  *width = first < 128                      ? 1
           : first >= 0xc2 && first <= 0xdf ? 2
           : first >= 0xe0 && first <= 0xef ? 3
           : first >= 0xf0 && first <= 0xf4 ? 4
                                            : 0;
  bool valid = *width != 0;
  for (size_t i = 1; valid && i < *width; i++) {
    int b = peek(rt, port, ahead + i);
    if (b == -2) return -2;
    if (b < 0) valid = false;
    else bytes[i] = (unsigned char)b;
  }
  if (!valid || !oti_utf8_scalar(bytes, 0, *width)) {
    decode_failure(rt, *port, ahead);
    return -2;
  }
  oti_utf8_next((char*)bytes, *width, 0, cp);
  return 0;
}

/* With threads, a call's bytes enter the buffer whole under the port's
 * writer ownership, so concurrent calls never split one another. Standard
 * ports still flush every call and other ports when full, as without threads.
 * pending_output marks bytes a call appended before parking in its flush; a
 * call larger than the buffer is the only other one appended before a flush. */
static bool append_owned(ot_state* rt, ot_value* port, const char* bytes, size_t n, bool waits) {
  if (!write_lock(rt, port)) return false;
  if (waits && rt->pending_output == *port) return flush(rt, port);
  oti_port_obj* p = port_object(*port);
  if (n > p->capacity - p->length && p->length && !flush(rt, port)) return false;
  p = port_object(*port);
  bool large = n > p->capacity - p->length;
  if (large) {
    ot_value data = oti_bytes_new(rt, n);
    if (!data) return false;
    p = port_object(*port);
    p->buffer = data;
    p->capacity = n;
  }
  memcpy(oti_bytes_data(p->buffer) + p->length, bytes, n);
  p->length += n;
  if (p->kind != 2 && !large) return true;
  if (waits) rt->pending_output = *port;
  return flush(rt, port);
}

static bool append(ot_state* rt, const char* who, ot_value* port, const char* bytes, size_t n) {
  if (!check(rt, who, (*port), false)) return false;
  if (port_object(*port)->kind >= 2) {
    bool waits = can_wait(rt);
    if (waits || port_object(*port)->writer != OT_NIL)
      return append_owned(rt, port, bytes, n, waits);
  }
  if (port_object(*port)->kind >= 2) {
    while (n) {
      if (port_object(*port)->length == port_object(*port)->capacity && !flush(rt, port))
        return false;
      size_t room = port_object(*port)->capacity - port_object(*port)->length;
      size_t take = n < room ? n : room;
      memcpy(oti_bytes_data(port_object(*port)->buffer) + port_object(*port)->length, bytes, take);
      port_object(*port)->length += take;
      bytes += take;
      n -= take;
      if (port_object(*port)->length == port_object(*port)->capacity && !flush(rt, port))
        return false;
    }
    return port_object(*port)->kind != 2 || flush(rt, port);
  }
  size_t length = port_object(*port)->length;
  if (n > SIZE_MAX - length) return oti_error(rt, "port output too large");
  if (length + n > port_object(*port)->capacity) {
    size_t capacity = port_object(*port)->capacity;
    if (capacity > SIZE_MAX / 2) capacity = length + n;
    else capacity *= 2;
    if (capacity < 64) capacity = 64;
    if (capacity < length + n) capacity = length + n;
    ot_value data = oti_alloc(rt, K_BUFFER_DATA, 0, capacity);
    if (data) {
      if (length)
        memcpy(oti_as_buffer_data(data)->bytes,
               oti_as_buffer_data(port_object(*port)->buffer)->bytes, length);
      port_object(*port)->buffer = data;
      port_object(*port)->capacity = capacity;
    }
    if (!data) return false;
  }
  if (n) memcpy(oti_as_buffer_data(port_object(*port)->buffer)->bytes + length, bytes, n);
  port_object(*port)->length += n;
  return true;
}

enum { DISPLAY, WRITE, DISPLAY_LINE };

/* display-to, write-to, and %display-line-to, which adds a newline to the
 * same write so concurrent lines stay whole. */
BUILTIN(port_print) {
  ot_value p = rt->stack[first++];
  count--;
  if (rt->threads) oti_thread_io_retry(rt);
  if (!check(rt, self->name, p, false)) return 0;
  oti_out out = {0};
  for (size_t i = 0; i < count; i++) {
    if (i) oti_puts(&out, " ");
    oti_print(rt, &out, rt->stack[first + i], self->op == WRITE);
  }
  if (self->op == DISPLAY_LINE) oti_puts(&out, "\n");
  bool ok = !out.failed;
  oti_roots root;
  oti_roots_push(&rt->heap, &root, &p, 1);
  if (ok) ok = append(rt, self->name, &p, out.bytes, out.length);
  else oti_error(rt, "cannot format port output");
  if (ok || !oti_thread_parked(rt)) write_unlock(rt, p, !ok);
  oti_roots_pop(&rt->heap, &root);
  oti_out_free(&out);
  return !ok && oti_thread_parked(rt) ? OTI_PARKED : ok ? OT_NIL : 0;
}

static bool range(ot_state* rt, size_t first, size_t count, size_t n, size_t* start, size_t* end) {
  *start = 0;
  *end = n;
  if ((count && !oti_natural(rt->stack[first], start)) ||
      (count > 1 && !oti_natural(rt->stack[first + 1], end)) || *start > *end || *end > n)
    return oti_error(rt, "invalid port slice");
  return true;
}

BUILTIN(port_open_ports) {
  size_t base = rt->sp;
  for (size_t i = 0; i < rt->open_port_count; i++) oti_push(rt, rt->open_ports[i]);
  return oti_pop_array(rt, base);
}

/* %standard-input, %standard-output and %standard-error */
BUILTIN(port_standard) { return standard(rt, (unsigned)self->op); }

/* input-port?, output-port?, input-port-open? and output-port-open? */
BUILTIN(port_predicate) {
  ot_value p = rt->stack[first];
  return ot_bool(oti_kind(p, K_PORT) && port_object(p)->input == ((self->op & INPUT) != 0) &&
                 !(self->op & OPEN && port_object(p)->closed));
}

/* (terminal-port? value): whether what is written goes to a terminal, or what
 * is read comes from one. */
BUILTIN(port_terminal) {
#ifndef OTIUM_FREESTANDING
  ot_value p = rt->stack[first];
  if (oti_kind(p, K_PORT) && !port_object(p)->closed) {
    const oti_port_obj* port = port_object(p);
    return ot_bool((port->kind == 2 || port->kind == 3) && port->host.read == fd_read &&
                   isatty((int)port->handle));
  }
#endif
  return OT_FALSE;
}

/* open-input-string, open-input-bytevector, open-output-string and open-output-bytevector */
PORT_BUILTIN(port_open_memory) {
  bool input = self->op & INPUT, string = self->op & TEXT;
  size_t n = 0;
  if (input) {
    if (!oti_kind(rt->stack[first], string ? K_STRING : K_BYTEVECTOR))
      return oti_fail_type(rt, self->name, string ? "a string" : "a bytevector", rt->stack[first]);
    n = oti_bytes_length(rt->stack[first]);
  }
  live[0] = oti_alloc(rt, K_PORT, 7, OTI_BYTES(oti_port_obj, 7));
  if (!live[0]) return 0;
  port_object(live[0])->input = input;
  port_object(live[0])->kind = string ? 0 : 1;
  port_object(live[0])->length = n;
  if (input) {
    ot_value bytes = oti_text_from(rt, K_BYTEVECTOR, rt->stack[first], 0, n);
    if (!bytes) return 0;
    port_object(live[0])->buffer = bytes;
  }
  return live[0];
}

PORT_BUILTIN(port_close) {
  if (!oti_kind(rt->stack[first], K_PORT)) return oti_fail(rt, "close needs a port");
  live[0] = rt->stack[first];
  if (port_object(live[0])->closed) return OT_NIL;
  if (port_object(live[0])->busy) return oti_fail(rt, "port callback reentry");
  if (!port_object(live[0])->input && !flush(rt, &live[0])) return 0;
  if (port_object(live[0])->kind == 3 &&
      !callback(rt, &live[0], port_object(live[0])->close, false, 0, 0))
    return 0;
  oti_thread_io_wake(rt, port_object(live[0])->waitq);
  int error = 0;
  if (port_object(live[0])->kind == 4) {
    oti_port_obj* p = port_object(live[0]);
    host_begin(rt, live[0]);
    error = p->host.close(p->userdata, p->handle);
    bool entered = host_end(rt, live[0]);
    port_object(live[0])->closed = true;
    unregister_port(rt, live[0]);
    if (!entered) return 0;
    return error ? oti_file_error(rt, "close-port", port_object(live[0])->name, error) : OT_NIL;
  }
  port_object(live[0])->closed = true;
  unregister_port(rt, live[0]);
  return error ? oti_file_error(rt, "close-port", port_object(live[0])->name, error) : OT_NIL;
}

/* get-output-string and get-output-bytevector */
PORT_BUILTIN(port_get_output) {
  bool string = self->op & TEXT;
  live[0] = rt->stack[first];
  if (!check(rt, self->name, live[0], false)) return 0;
  if (port_object(live[0])->kind != (string ? 0u : 1u))
    return oti_fail_type(rt, self->name,
                         string ? "a string output port" : "a bytevector output port", live[0]);
  size_t n = port_object(live[0])->length;
  /* An empty port has no buffer yet; any empty source will do. */
  live[1] = n ? port_object(live[0])->buffer : live[0];
  size_t bad = string ? oti_utf8_invalid(oti_as_buffer_data(live[1])->bytes, 0, n) : SIZE_MAX;
  if (bad != SIZE_MAX) return oti_decode_error(rt, bad);
  return oti_text_from(rt, string ? K_STRING : K_BYTEVECTOR, live[1], 0, n);
}

/* The optional port argument of the read family and flush-output-port, or the
 * current port, in live[0]. */
static bool port_argument(ot_state* rt, const oti_builtin_def* self, size_t first, size_t count,
                          ot_value live[2]) {
  bool input = self->op & INPUT;
  live[0] = count ? rt->stack[first] : current_port(rt, input ? 0 : 1);
  return live[0] && check(rt, self->name, live[0], input);
}

PORT_BUILTIN(port_flush_output) {
  if (!port_argument(rt, self, first, count, live)) return 0;
  return flush(rt, &live[0]) ? OT_NIL : 0;
}

/* Copy first, because the source may be inside a heap object that moves while appending. */
static ot_value port_emit(ot_state* rt, const char* who, ot_value live[2], const char* source,
                          size_t n) {
  if (!n) return append(rt, who, &live[0], "", 0) ? OT_NIL : 0;
  char local[256];
  char* copy = n <= sizeof(local) ? local : malloc(n);
  if (!copy) return oti_fail(rt, "out of host memory");
  memcpy(copy, source, n);
  bool ok = append(rt, who, &live[0], copy, n);
  if (copy != local) free(copy);
  return ok ? OT_NIL : 0;
}

/* read-u8 and peek-u8 */
PORT_BUILTIN(port_read_u8) {
  if (!port_argument(rt, self, first, count, live)) return 0;
  int c = peek(rt, &live[0], 0);
  if (c == -2) return 0;
  if (c == -1) return OT_EOF;
  if (self->op & ADVANCE) consume(live[0], 1);
  return ot_int(c);
}

/* read-char and peek-char */
PORT_BUILTIN(port_read_char) {
  if (!port_argument(rt, self, first, count, live)) return 0;
  uint32_t cp;
  size_t width;
  int result = port_character(rt, &live[0], 0, &cp, &width);
  if (result < 0) return result == -1 ? OT_EOF : 0;
  if (self->op & ADVANCE) consume(live[0], width);
  return ((ot_value)cp << 8) | TAG_CHAR;
}

/* The bulk primitives the core library's readers and writers are built on.
 * Reads look ahead from the read point without consuming, so a call that
 * parks is simply made again, and one %port-take! consumes what they found,
 * unless another thread read from the port in the meantime. */

static size_t read_point(ot_value p) {
  oti_port_obj* s = port_object(p);
  return s->kind < 2 ? s->position : s->offset;
}

static size_t buffered(ot_value p) { return port_object(p)->length - read_point(p); }

static bool input_port(ot_state* rt, const oti_builtin_def* self, size_t first, ot_value live[2]) {
  live[0] = rt->stack[first];
  return check(rt, self->name, live[0], true);
}

/* Whether the port in live[0] has been read from since position, which a
 * read passes to every call after %port-position: 1 if so, and -1 when
 * position isn't one. */
static int moved(ot_state* rt, const char* who, ot_value live[2], ot_value position) {
  if (!oti_is_integer(position) || oti_integer_value(position) < 0) {
    oti_type_error(rt, who, "a port position", position);
    return -1;
  }
  return port_object(live[0])->position != (uint64_t)oti_integer_value(position);
}

/* (%port-position port): the number of bytes read from port so far. */
PORT_BUILTIN(port_position) {
  if (!input_port(rt, self, first, live)) return 0;
  return oti_integer(rt, (int64_t)port_object(live[0])->position);
}

/* (%port-fill port need): read until at least need bytes are buffered past
 * the read point, or the input ends, and return how many are. */
PORT_BUILTIN(port_fill) {
  if (!input_port(rt, self, first, live)) return 0;
  size_t need;
  if (!oti_natural(rt->stack[first + 1], &need))
    return oti_fail_type(rt, "%port-fill", "a nonnegative count", rt->stack[first + 1]);
  if (need && peek(rt, &live[0], need - 1) == -2) return 0;
  return ot_int((intptr_t)buffered(live[0]));
}

/* (%port-byte port position at): the byte at offset at from the read point,
 * or EOF; #f when the port has moved on from position. */
PORT_BUILTIN(port_byte) {
  if (!input_port(rt, self, first, live)) return 0;
  int stale = moved(rt, self->name, live, rt->stack[first + 1]);
  if (stale) return stale < 0 ? 0 : OT_FALSE;
  size_t at;
  if (!oti_natural(rt->stack[first + 2], &at))
    return oti_fail_type(rt, self->name, "a nonnegative offset", rt->stack[first + 2]);
  int c = peek(rt, &live[0], at);
  return c == -2 ? 0 : c == -1 ? OT_EOF : ot_int(c);
}

/* (%port-scan port position from set until limit): walk characters from
 * byte offset from, stopping before one whose membership in the string set
 * equals until, or after limit characters; a nil set or limit never stops.
 * Return the offset reached, or -1 minus it when the input ended first; #f
 * when the port has moved on from position. */
PORT_BUILTIN(port_scan) {
  if (!input_port(rt, self, first, live)) return 0;
  int stale = moved(rt, self->name, live, rt->stack[first + 1]);
  if (stale) return stale < 0 ? 0 : OT_FALSE;
  size_t at, limit = SIZE_MAX, items = 0;
  live[1] = rt->stack[first + 3];
  bool any = live[1] != OT_NIL;
  bool until = rt->stack[first + 4] != OT_FALSE && rt->stack[first + 4] != OT_NIL;
  if (!oti_natural(rt->stack[first + 2], &at))
    return oti_fail_type(rt, self->name, "a nonnegative offset", rt->stack[first + 2]);
  if (rt->stack[first + 5] != OT_NIL && !oti_natural(rt->stack[first + 5], &limit))
    return oti_fail_type(rt, self->name, "a nonnegative count", rt->stack[first + 5]);
  if (any && !oti_kind(live[1], K_STRING))
    return oti_fail_type(rt, self->name, "a character set string", live[1]);
  /* ASCII members as a bitmap; wide is whether there are others. */
  uint64_t ascii[2] = {0, 0};
  bool wide = false;
  for (size_t i = 0, n = any ? oti_bytes_length(live[1]) : 0; i < n; i++) {
    unsigned char b = oti_bytes_data(live[1])[i];
    if (b < 128) ascii[b >> 6] |= (uint64_t)1 << (b & 63);
    else wide = true;
  }
  while (items < limit) {
    if (!ot_poll_interrupt(rt)) return 0;
    const unsigned char* data = oti_bytes_data(port_object(live[0])->buffer) + read_point(live[0]);
    size_t end = buffered(live[0]);
    for (; at < end && items < limit && data[at] < 128; at++, items++)
      if (any && (bool)((ascii[data[at] >> 6] >> (data[at] & 63)) & 1) == until) return ot_int(at);
    if (items == limit) break;
    uint32_t cp;
    size_t width;
    int state = port_character(rt, &live[0], at, &cp, &width);
    if (state == -2) return 0;
    if (state == -1) return ot_int(-1 - (intptr_t)at);
    if (cp >= 128 && any) {
      bool found = false;
      size_t n = oti_bytes_length(live[1]);
      const char* set = (char*)oti_bytes_data(live[1]);
      for (size_t i = 0; wide && !found && i < n;) {
        uint32_t c;
        i = oti_utf8_next(set, n, i, &c);
        found = c == cp;
      }
      if (found == until) return ot_int(at);
    } else if (cp < 128) continue;
    at += width;
    items++;
  }
  return ot_int((intptr_t)at);
}

static bool datum_delimiter(int c) {
  return c == ' ' || (c >= '\t' && c <= '\r') || (c && strchr("()[]{}\";'`,", c));
}

/* (%port-datum port position): the offset where the next datum ends, found
 * without consuming; -1 minus it when only space and comments come before
 * the end of input, and #f when the port has moved on from position. The
 * string reader checks the syntax; only the boundary is found here, and
 * every byte that matters to it is ASCII. */
PORT_BUILTIN(port_datum) {
  if (!input_port(rt, self, first, live)) return 0;
  int stale = moved(rt, self->name, live, rt->stack[first + 1]);
  if (stale) return stale < 0 ? 0 : OT_FALSE;

  enum { NORMAL, ATOM, STRING, ESCAPE, COMMENT, CHAR_FIRST, CHAR_TOKEN } mode = NORMAL;

  char closers[512];
  size_t i = 0, depth = 0, token = 0, steps = 0;
  bool started = false, comma = false, hash = false;
  for (;;) {
    if (depth > sizeof(closers) || i > 16 * 1024 * 1024)
      return oti_fail(rt, "port datum exceeds reader limit");
    if (!(++steps & 4095) && !ot_poll_interrupt(rt)) return 0;
    int b = peek(rt, &live[0], i);
    if (b == -2) return 0;
    if (b == -1) break;
    /* Step over a whole character, so a multibyte one never looks like ASCII. */
    size_t next = i + (b < 0xc0 ? 1 : b < 0xe0 ? 2 : b < 0xf0 ? 3 : 4);
    bool delim = datum_delimiter(b);
    if (mode == ATOM) {
      size_t length = i - token;
      if (hash && length == 1 && b == '\\') mode = CHAR_FIRST;
      else if (hash && length == 1 && b == '`') mode = NORMAL;
      else if (hash && length == 3 && b == '(' && peek(rt, &live[0], token + 1) == 'u' &&
               peek(rt, &live[0], token + 2) == '8') {
        if (depth < sizeof(closers)) closers[depth] = ')';
        depth++;
        mode = NORMAL;
      } else if (delim) {
        if (!depth) break;
        mode = NORMAL;
        continue;
      }
    } else if (mode == CHAR_FIRST) {
      mode = delim ? NORMAL : CHAR_TOKEN;
      if (delim && !depth) {
        i = next;
        break;
      }
    } else if (mode == CHAR_TOKEN) {
      if (delim) {
        if (!depth) break;
        mode = NORMAL;
        continue;
      }
    } else if (mode == COMMENT) {
      if (b == '\n' || b == '\r') mode = NORMAL;
    } else if (mode == ESCAPE) mode = STRING;
    else if (mode == STRING) {
      if (b == '\\') mode = ESCAPE;
      else if (b == '"') {
        mode = NORMAL;
        if (!depth) {
          i = next;
          break;
        }
      }
    } else if (comma && b == '@') comma = false;
    else {
      comma = false;
      if (b == ';') mode = COMMENT;
      else if (b != ' ' && (b < '\t' || b > '\r')) {
        started = true;
        if (b == '(' || b == '[' || b == '{') {
          if (depth < sizeof(closers)) closers[depth] = b == '(' ? ')' : b == '[' ? ']' : '}';
          depth++;
        } else if (b == ')' || b == ']' || b == '}') {
          if (!depth || closers[depth - 1] != (char)b || !--depth) {
            i = next;
            break;
          }
        } else if (b == '"') mode = STRING;
        else if (b == ',' || b == '\'' || b == '`') comma = b == ',';
        else {
          token = i;
          hash = b == '#';
          mode = ATOM;
        }
      }
    }
    i = next;
  }
  /* Input can end inside a character; taking what there is reports it. */
  size_t n = i < buffered(live[0]) ? i : buffered(live[0]);
  return ot_int(started ? (intptr_t)n : -1 - (intptr_t)n);
}

/* (%port-take! port position n keep into [at]): consume n bytes, unless the
 * port is no longer at position, when it returns #f. into says what to make
 * of the first keep of them: :string, :count for their character count,
 * :bytevector, or a bytevector to copy them into from at, returning keep. */
PORT_BUILTIN(port_take) {
  if (!input_port(rt, self, first, live)) return 0;
  int stale = moved(rt, self->name, live, rt->stack[first + 1]);
  if (stale) return stale < 0 ? 0 : OT_FALSE;
  size_t n, keep, at = 0;
  live[1] = rt->stack[first + 4];
  if (!oti_natural(rt->stack[first + 2], &n) || !oti_natural(rt->stack[first + 3], &keep) ||
      keep > n || n > buffered(live[0]) || (count == 6 && !oti_natural(rt->stack[first + 5], &at)))
    return oti_fail(rt, "invalid port take");
  size_t from = read_point(live[0]);
  ot_value result;
  if (oti_kind(live[1], K_BYTEVECTOR)) {
    if (at > oti_bytes_length(live[1]) || keep > oti_bytes_length(live[1]) - at)
      return oti_fail(rt, "invalid port slice");
    memcpy(oti_bytes_data(live[1]) + at, oti_bytes_data(port_object(live[0])->buffer) + from, keep);
    result = ot_int((intptr_t)keep);
  } else if (!oti_kind(live[1], K_KEYWORD)) {
    return oti_fail(rt, "invalid port take");
  } else if (!strcmp((char*)oti_bytes_data(live[1]), ":bytevector")) {
    result = oti_bytes_new(rt, keep);
    if (!result) return 0;
    memcpy(oti_bytes_data(result), oti_bytes_data(port_object(live[0])->buffer) + from, keep);
  } else {
    bool string = !strcmp((char*)oti_bytes_data(live[1]), ":string");
    if (!string && strcmp((char*)oti_bytes_data(live[1]), ":count"))
      return oti_fail(rt, "invalid port take");
    const unsigned char* data = oti_bytes_data(port_object(live[0])->buffer) + from;
    size_t chars = 0;
    for (size_t i = 0; i < keep; chars++) {
      size_t next = data[i] < 128 ? i + 1 : oti_utf8_scalar(data, i, keep);
      if (!next) return decode_failure(rt, live[0], i);
      i = next;
    }
    result = string ? oti_text_from(rt, K_STRING, port_object(live[0])->buffer, from, keep)
                    : ot_int((intptr_t)chars);
    if (!result) return 0;
  }
  consume(live[0], n);
  return result;
}

/* (%port-write port data [start end]): append a string's or bytevector's
 * bytes from start to end, a character or a byte, as one write. */
PORT_BUILTIN(port_write) {
  live[0] = rt->stack[first];
  live[1] = rt->stack[first + 1];
  if (!check(rt, self->name, live[0], false)) return 0;
  char one[4];
  if ((live[1] & 255) == TAG_CHAR)
    return port_emit(rt, self->name, live, one, oti_utf8_encode((uint32_t)(live[1] >> 8), one));
  size_t byte;
  if (oti_natural(live[1], &byte)) {
    if (byte > 255) return oti_fail_type(rt, self->name, "a byte", live[1]);
    one[0] = (char)byte;
    return port_emit(rt, self->name, live, one, 1);
  }
  if (!oti_kind(live[1], K_STRING) && !oti_kind(live[1], K_BYTEVECTOR))
    return oti_fail_type(rt, self->name, "a string, bytevector, character or byte", live[1]);
  size_t start, end;
  if (!range(rt, first + 2, count - 2, oti_bytes_length(live[1]), &start, &end)) return 0;
  return port_emit(rt, self->name, live, (char*)oti_bytes_data(live[1]) + start, end - start);
}

/* Runs a port builtin with two rooted slots, the first for its port. The
 * call may be a parked one made again, and may park. */
BUILTIN(port_call) {
  ot_value live[2] = {OT_NIL, OT_NIL};
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, live, 2);
  if (rt->threads) oti_thread_io_retry(rt);
  ot_value result = self->port(rt, self, first, count, live);
  if (result || !oti_thread_parked(rt)) write_unlock(rt, live[0], !result);
  oti_roots_pop(&rt->heap, &roots);
  return !result && oti_thread_parked(rt) ? OTI_PARKED : result;
}

const oti_builtin_def oti_port_builtins[] = {
    {"port?", 1, 1, oti_kind_p, .op = K_PORT},
    {"input-port?", 1, 1, port_predicate, .op = INPUT},
    {"output-port?", 1, 1, port_predicate, .op = OUTPUT},
    {"input-port-open?", 1, 1, port_predicate, .op = INPUT | OPEN},
    {"output-port-open?", 1, 1, port_predicate, .op = OUTPUT | OPEN},
    {"terminal-port?", 1, 1, port_terminal},
    {"%standard-input", 0, 0, port_standard, .op = 0},
    {"%standard-output", 0, 0, port_standard, .op = 1},
    {"%standard-error", 0, 0, port_standard, .op = 2},
    {"open-ports", 0, 0, port_open_ports},
    {"display-to", 1, ANY, port_print, .op = DISPLAY},
    {"write-to", 1, ANY, port_print, .op = WRITE},
    {"%display-line-to", 1, ANY, port_print, .op = DISPLAY_LINE},
    {"open-input-string", 1, 1, port_call, INPUT | TEXT, .port = port_open_memory},
    {"open-output-string", 0, 0, port_call, OUTPUT | TEXT, .port = port_open_memory},
    {"open-input-bytevector", 1, 1, port_call, INPUT, .port = port_open_memory},
    {"open-output-bytevector", 0, 0, port_call, OUTPUT, .port = port_open_memory},
    {"get-output-string", 1, 1, port_call, OUTPUT | TEXT, .port = port_get_output},
    {"get-output-bytevector", 1, 1, port_call, OUTPUT, .port = port_get_output},
    {"open-input-file", 1, 2, port_call, INPUT, .port = open_file},
    {"open-output-file", 1, 2, port_call, OUTPUT, .port = open_file},
    {"make-input-port", 2, 2, port_call, INPUT, .port = make_custom},
    {"make-output-port", 2, 2, port_call, OUTPUT, .port = make_custom},
    {"close-port", 1, 1, port_call, .port = port_close},
    {"flush-output-port", 0, 1, port_call, OUTPUT, .port = port_flush_output},
    {"read-u8", 0, 1, port_call, INPUT | ADVANCE, .port = port_read_u8},
    {"peek-u8", 0, 1, port_call, INPUT, .port = port_read_u8},
    {"read-char", 0, 1, port_call, INPUT | ADVANCE, .port = port_read_char},
    {"peek-char", 0, 1, port_call, INPUT, .port = port_read_char},
    {"%port-position", 1, 1, port_call, .port = port_position},
    {"%port-fill", 2, 2, port_call, .port = port_fill},
    {"%port-byte", 3, 3, port_call, .port = port_byte},
    {"%port-scan", 6, 6, port_call, .port = port_scan},
    {"%port-datum", 2, 2, port_call, .port = port_datum},
    {"%port-take!", 5, 6, port_call, .port = port_take},
    {"%port-write", 2, 4, port_call, .port = port_write},
    {0},
};

bool ot_flush_ports(ot_state* rt) {
  if (!oti_host_entry(rt)) return false;
  if (rt->frame_count || rt->evaluating || rt->compiling || rt->eval_depth)
    return oti_error(rt, "port flushing requires an idle runtime");
  oti_pending pending;
  oti_roots pending_roots[2];
  oti_take_pending(rt, &pending);
  oti_root_pending(rt, &pending, pending_roots);
  size_t count = rt->open_port_count;
  ot_value local[16];
  ot_value* ports = !count ? NULL : count <= 16 ? local : malloc(count * sizeof(ot_value));
  bool ok = !count || ports;
  if (!ok) oti_error(rt, "out of host memory");
  else {
    if (count) memcpy(ports, rt->open_ports, count * sizeof(ot_value));
    oti_roots roots;
    oti_roots_push(&rt->heap, &roots, ports, count);
    for (size_t i = 0; ok && i < count; i++) {
      if (!ot_poll_interrupt(rt)) {
        ok = false;
        break;
      }
      if (!port_object(ports[i])->input && !port_object(ports[i])->closed)
        ok = flush(rt, &ports[i]);
    }
    oti_roots_pop(&rt->heap, &roots);
  }
  if (ports != local) free(ports);
  oti_roots_pop(&rt->heap, &pending_roots[1]);
  oti_roots_pop(&rt->heap, &pending_roots[0]);
  if (ok) oti_restore_pending(rt, &pending);
  else oti_release_error(&pending.error);
  return ok;
}
