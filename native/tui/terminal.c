// Terminals for otium/tui/terminal.ot: raw mode, size, and reads and writes that
// never block. A terminal taken over is given back when the process exits or
// is told to end, even if Otium code can't run any more.

// glibc hides sigaction, O_CLOEXEC and cfmakeraw in strict C.
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

enum { TUI_WAIT = -1, TUI_ERROR = -3 };

typedef struct tui_terminal tui_terminal;

struct tui_terminal {
  int fd;
  struct termios before;
  volatile sig_atomic_t taken;
  // The process that took it over.
  pid_t owner;
  // What to write when giving the terminal back.
  char leave[256];
  size_t leave_size;
  tui_terminal* next;
};

// Signal handlers walk this, so entries are only added whole, and never freed.
static tui_terminal* volatile terminals;
static int resized[2] = {-1, -1};

static void give_back(tui_terminal* t) {
  // A forked child has these handlers until it resets them, and may be told to
  // end before that. The terminal isn't its to give back.
  if (!t->taken || t->owner != getpid()) return;
  t->taken = 0;
  // Blocking again, or the end of this could be lost.
  fcntl(t->fd, F_SETFL, fcntl(t->fd, F_GETFL) & ~O_NONBLOCK);
  size_t done = 0;
  while (done < t->leave_size) {
    ssize_t n = write(t->fd, t->leave + done, t->leave_size - done);
    if (n > 0) done += (size_t)n;
    else if (n == 0 || errno != EINTR) break;
  }
  tcsetattr(t->fd, TCSAFLUSH, &t->before);
}

static void give_all_back(void) {
  for (tui_terminal* t = terminals; t; t = t->next) give_back(t);
}

static void on_end(int sig) {
  give_all_back();
  signal(sig, SIG_DFL);
  raise(sig);
}

static void on_resize(int sig) {
  (void)sig;
  int error = errno;
  if (write(resized[1], "", 1) < 0) {}  // Full means it is already noted.
  errno = error;
}

static void set_up(void) {
  static int done;
  if (done) return;
  done = 1;
  atexit(give_all_back);
  static const int ends[] = {SIGTERM, SIGHUP, SIGQUIT, SIGSEGV, SIGBUS, SIGABRT};
  for (size_t i = 0; i < sizeof ends / sizeof *ends; i++) {
    struct sigaction old, action = {.sa_handler = on_end};
    sigemptyset(&action.sa_mask);
    // Leave alone what the runtime or the user already handles or ignores.
    if (sigaction(ends[i], NULL, &old) == 0 && old.sa_handler == SIG_DFL)
      sigaction(ends[i], &action, NULL);
  }
  if (pipe(resized) < 0) return;
  for (int i = 0; i < 2; i++) {
    fcntl(resized[i], F_SETFD, FD_CLOEXEC);
    fcntl(resized[i], F_SETFL, O_NONBLOCK);
  }
  struct sigaction action = {.sa_handler = on_resize, .sa_flags = SA_RESTART};
  sigemptyset(&action.sa_mask);
  sigaction(SIGWINCH, &action, NULL);
}

#pragma GCC visibility push(default)

// Open the terminal at path, or the one the process was started in when path
// is empty. NULL when there is none. This has a file description of its own,
// so not blocking here doesn't change the shell's.
tui_terminal* tui_open(const char* path) {
  for (int fd = 0; !*path && fd < 3; fd++) {
    const char* name = ttyname(fd);
    if (name) path = name;
  }
  if (!*path) return NULL;
  int fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) return NULL;
  tui_terminal* t = calloc(1, sizeof *t);
  if (!t || !isatty(fd)) {
    free(t);
    close(fd);
    return NULL;
  }
  t->fd = fd;
  t->next = terminals;
  terminals = t;
  return t;
}

int tui_fd(const tui_terminal* t) { return t->fd; }

// A descriptor that can be read once the process's terminal has been resized.
int tui_resize_fd(void) { return resized[0]; }

void tui_resize_seen(void) {
  char bytes[64];
  while (read(resized[0], bytes, sizeof bytes) > 0) {}
}

// Turn off echo, line editing and the signal keys. leave is written when the
// terminal is given back. Returns whether it worked.
int tui_take(tui_terminal* t, const char* leave) {
  size_t size = strlen(leave);
  if (t->taken || size > sizeof t->leave || tcgetattr(t->fd, &t->before) < 0) return 0;
  set_up();
  memcpy(t->leave, leave, size);
  t->leave_size = size;
  struct termios raw = t->before;
  cfmakeraw(&raw);
  t->owner = getpid();
  t->taken = 1;
  if (tcsetattr(t->fd, TCSAFLUSH, &raw) == 0) return 1;
  t->taken = 0;
  return 0;
}

void tui_close(tui_terminal* t) {
  give_back(t);
  close(t->fd);
}

// Columns and rows, into size. Returns whether they are known.
int tui_size(const tui_terminal* t, int size[2]) {
  struct winsize w;
  if (ioctl(t->fd, TIOCGWINSZ, &w) < 0 || !w.ws_col || !w.ws_row) return 0;
  size[0] = w.ws_col;
  size[1] = w.ws_row;
  return 1;
}

// A byte count, TUI_WAIT, or TUI_ERROR, which the end of input also is.
long tui_read(tui_terminal* t, void* bytes, size_t size) {
  ssize_t n;
  do {
    n = read(t->fd, bytes, size);
  } while (n < 0 && errno == EINTR);
  if (n > 0) return n;
  return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) ? TUI_WAIT : TUI_ERROR;
}

long tui_write(tui_terminal* t, const void* bytes, size_t size) {
  ssize_t n;
  do {
    n = write(t->fd, bytes, size);
  } while (n < 0 && errno == EINTR);
  if (n >= 0) return n;
  return errno == EAGAIN || errno == EWOULDBLOCK ? TUI_WAIT : TUI_ERROR;
}

#pragma GCC visibility pop
