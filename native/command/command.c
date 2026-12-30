// Child processes for lib/otium/command.ot: start one, read its output, see how
// it ended and stop it. Nothing here blocks.

// glibc hides sigaction and NSIG in strict C.
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#ifdef __APPLE__
#include <crt_externs.h>
#define environ (*_NSGetEnviron())
#else
extern char** environ;
#endif

#pragma GCC visibility push(default)

enum { COMMAND_WAIT = -1, COMMAND_ERROR = -3 };

static void close_pipe(int ends[2]) {
  if (ends[0] >= 0) close(ends[0]);
  if (ends[1] >= 0) close(ends[1]);
}

static int open_pipe(int ends[2]) {
  if (pipe(ends) < 0) {
    ends[0] = ends[1] = -1;
    return -1;
  }
  for (int i = 0; i < 2; i++) fcntl(ends[i], F_SETFD, FD_CLOEXEC);
  fcntl(ends[0], F_SETFL, O_NONBLOCK);
  return 0;
}

// Run path with argv in directory, or in this process's for NULL. Its output
// goes to a pipe whose other end is stored in outputs[0], and its errors to
// the same one, or with separate to another in outputs[1]. It gets no input and
// a session of its own, so stopping it can stop what it started, and it can't
// prompt on the terminal. Returns its pid or -errno. A child that can't exec
// exits with status 127, and one that can't enter directory with 126.
int ot_command_start(const char* path, char* const argv[], const char* directory, int separate,
                     int outputs[2]) {
  int out_ends[2] = {-1, -1}, error_ends[2] = {-1, -1};
  if (open_pipe(out_ends) < 0 || (separate && open_pipe(error_ends) < 0)) {
    int error = errno;
    close_pipe(out_ends);
    close_pipe(error_ends);
    return -error;
  }
  long limit = sysconf(_SC_OPEN_MAX);
  if (limit < 0 || limit > 65536) limit = 65536;
  char** environment = environ;

  pid_t pid = fork();
  if (pid < 0) {
    int error = errno;
    close_pipe(out_ends);
    close_pipe(error_ends);
    return -error;
  }
  if (pid > 0) {
    close(out_ends[1]);
    if (separate) close(error_ends[1]);
    outputs[0] = out_ends[0];
    outputs[1] = error_ends[0];
    return pid;
  }

  // The child inherits the runtime's signal handlers and mask.
  struct sigaction action = {.sa_handler = SIG_DFL};
  sigemptyset(&action.sa_mask);
  for (int sig = 1; sig < NSIG; sig++) {
    if (sig != SIGKILL && sig != SIGSTOP) sigaction(sig, &action, NULL);
  }
  sigset_t none;
  sigemptyset(&none);
  sigprocmask(SIG_SETMASK, &none, NULL);

  setsid();
  // Move the pipes clear of the standard streams, which may have been closed.
  int out = fcntl(out_ends[1], F_DUPFD, 3);
  int errors = separate ? fcntl(error_ends[1], F_DUPFD, 3) : out;
  int in = open("/dev/null", O_RDONLY);
  if (out < 0 || errors < 0 || in < 0 || dup2(in, 0) < 0 || dup2(out, 1) < 0 || dup2(errors, 2) < 0)
    _exit(126);
  if (directory && chdir(directory) < 0) _exit(126);
  for (int fd = 3; fd < limit; fd++) close(fd);
  execve(path, argv, environment);
  _exit(127);
}

// A byte count, 0 at the end, COMMAND_WAIT when there is nothing yet, or COMMAND_ERROR.
long ot_command_read(int fd, void* bytes, size_t size) {
  ssize_t n;
  do {
    n = read(fd, bytes, size);
  } while (n < 0 && errno == EINTR);
  if (n >= 0) return n;
  return errno == EAGAIN || errno == EWOULDBLOCK ? COMMAND_WAIT : COMMAND_ERROR;
}

// How the child ended: its exit status, or 256 plus the signal that ended it.
// COMMAND_WAIT while it runs. Once this has answered, the child is gone.
int ot_command_ended(int pid) {
  int status;
  pid_t result;
  do {
    result = waitpid(pid, &status, WNOHANG);
  } while (result < 0 && errno == EINTR);
  if (result == 0) return COMMAND_WAIT;
  if (result < 0) return COMMAND_ERROR;
  return WIFEXITED(status) ? WEXITSTATUS(status) : 256 + WTERMSIG(status);
}

// Send a signal, SIGTERM or SIGKILL, to the child and what it started.
void ot_command_stop(int pid, int force) {
  int sig = force ? SIGKILL : SIGTERM;
  // Just after the fork the child may not have its own session yet.
  if (kill(-pid, sig) < 0) kill(pid, sig);
}

// The same, for what is left once the child itself is gone.
void ot_command_stop_rest(int pid) { kill(-pid, SIGKILL); }

void ot_command_close(int fd) { close(fd); }

#pragma GCC visibility pop
