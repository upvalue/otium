// Child processes for agent/command.ot: start one, read its output, see how it
// ended and stop it. Nothing here blocks.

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

enum { AGENT_WAIT = -1, AGENT_ERROR = -3 };

// Run path with argv, its output and errors both going to a pipe whose other
// end is stored in *output. It gets no input and a session of its own, so
// stopping it can stop what it started, and it can't prompt on the terminal.
// Returns its pid or -errno. A child that can't exec exits with status 127.
int agent_spawn(const char* path, char* const argv[], int* output) {
  int ends[2];
  if (pipe(ends) < 0) return -errno;
  for (int i = 0; i < 2; i++) fcntl(ends[i], F_SETFD, FD_CLOEXEC);
  fcntl(ends[0], F_SETFL, O_NONBLOCK);
  long limit = sysconf(_SC_OPEN_MAX);
  if (limit < 0 || limit > 65536) limit = 65536;
  char** environment = environ;

  pid_t pid = fork();
  if (pid < 0) {
    int error = errno;
    close(ends[0]);
    close(ends[1]);
    return -error;
  }
  if (pid > 0) {
    close(ends[1]);
    *output = ends[0];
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
  // Move the pipe clear of the standard streams, which may have been closed.
  int out = fcntl(ends[1], F_DUPFD, 3);
  int in = open("/dev/null", O_RDONLY);
  if (out < 0 || in < 0 || dup2(in, 0) < 0 || dup2(out, 1) < 0 || dup2(out, 2) < 0) _exit(126);
  for (int fd = 3; fd < limit; fd++) close(fd);
  execve(path, argv, environment);
  _exit(127);
}

// A byte count, 0 at the end, AGENT_WAIT when there is nothing yet, or AGENT_ERROR.
long agent_read(int fd, void* bytes, size_t size) {
  ssize_t n;
  do {
    n = read(fd, bytes, size);
  } while (n < 0 && errno == EINTR);
  if (n >= 0) return n;
  return errno == EAGAIN || errno == EWOULDBLOCK ? AGENT_WAIT : AGENT_ERROR;
}

// How the child ended: its exit status, or 256 plus the signal that ended it.
// AGENT_WAIT while it runs. Once this has answered, the child is gone.
int agent_ended(int pid) {
  int status;
  pid_t result;
  do {
    result = waitpid(pid, &status, WNOHANG);
  } while (result < 0 && errno == EINTR);
  if (result == 0) return AGENT_WAIT;
  if (result < 0) return AGENT_ERROR;
  return WIFEXITED(status) ? WEXITSTATUS(status) : 256 + WTERMSIG(status);
}

// Send a signal, SIGTERM or SIGKILL, to the child and what it started.
void agent_stop(int pid, int force) {
  int sig = force ? SIGKILL : SIGTERM;
  // Just after the fork the child may not have its own session yet.
  if (kill(-pid, sig) < 0) kill(pid, sig);
}

// The same, for what is left once the child itself is gone.
void agent_stop_rest(int pid) { kill(-pid, SIGKILL); }

void agent_close(int fd) { close(fd); }

#pragma GCC visibility pop
