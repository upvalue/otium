#define _POSIX_C_SOURCE 200809L
#include "line-edit.h"
#include "bestline.h"

#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

static void (*idle_service)(void*);
static void* idle_userdata;

static int service_poll(int fd, int events, int timeout) {
  struct pollfd item = {fd, (short)events, 0};
  int remaining = timeout;
  for (;;) {
    if (idle_service) idle_service(idle_userdata);
    int slice = idle_service && (remaining < 0 || remaining > 25) ? 25 : remaining;
    int result = poll(&item, 1, slice);
    if (result || remaining == 0) return result;
    if (remaining > 0) {
      remaining -= slice;
      if (remaining <= 0) return 0;
    }
  }
}

static int service_read(int fd, void* buffer, int length) {
  if (idle_service && service_poll(fd, POLLIN, -1) < 0) return -1;
  return (int)read(fd, buffer, (size_t)length);
}

void ot_line_set_service(void (*service)(void*), void* userdata) {
  idle_service = service;
  idle_userdata = userdata;
  bestlineUserIO(service_read, NULL, service_poll);
}

/* ,help prints the editing keys. */
static int help_command(const char* input) {
  while (isspace((unsigned char)*input)) ++input;
  if (strncmp(input, ",help", 5)) return 0;
  for (input += 5; isspace((unsigned char)*input); ++input) {}
  if (*input) return 0;
  puts("Ctrl-R searches history; Ctrl-X Ctrl-E opens $VISUAL/$EDITOR.\n"
       "Ctrl-C cancels input; Ctrl-D on an empty line exits.");
  return 1;
}

static char* line;
static int interrupted;

static void reading_interrupt(int number) { (void)number; }

int ot_line_interrupted(void) { return interrupted; }

static char* edit_file(const char* input) {
  const char* editor = getenv("VISUAL");
  if (!editor || !*editor) editor = getenv("EDITOR");
  if (!editor || !*editor) editor = "vi";
  const char* tmp = getenv("TMPDIR");
  if (!tmp || !*tmp) tmp = "/tmp";
  char* path = malloc(strlen(tmp) + 32);
  char* command = malloc(strlen(editor) + 16);
  char* result = NULL;
  FILE* file = NULL;
  int status = 0;
  if (!path || !command) goto done;
  sprintf(path, "%s/otium-edit-XXXXXX", tmp);
  int fd = mkstemp(path);
  if (fd < 0) goto done;
  file = fdopen(fd, "w");
  if (!file) {
    close(fd);
    goto remove_file;
  }
  int written = fputs(input, file);
  int closed = fclose(file);
  file = NULL;
  if (written == EOF || closed != 0) goto remove_file;

  /* The editor is a shell command; the generated filename is a separate argument. */
  sprintf(command, "%s \"$1\"", editor);
  struct sigaction ignore = {0}, old_int, old_quit;
  ignore.sa_handler = SIG_IGN;
  sigemptyset(&ignore.sa_mask);
  sigaction(SIGINT, &ignore, &old_int);
  sigaction(SIGQUIT, &ignore, &old_quit);
  pid_t child = fork();
  if (child == 0) {
    signal(SIGINT, SIG_DFL);
    signal(SIGQUIT, SIG_DFL);
    execl("/bin/sh", "sh", "-c", command, "otium-editor", path, (char*)NULL);
    _exit(127);
  }
  pid_t waited = -1;
  if (child > 0) {
    do {
      waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
  }
  sigaction(SIGQUIT, &old_quit, NULL);
  sigaction(SIGINT, &old_int, NULL);
  if (waited < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    fputs("otium: editor failed; keeping original input\n", stderr);
    goto remove_file;
  }
  file = fopen(path, "rb");
  if (!file || fseek(file, 0, SEEK_END) != 0) goto remove_file;
  long length = ftell(file);
  if (length < 0 || fseek(file, 0, SEEK_SET) != 0) goto remove_file;
  result = malloc((size_t)length + 1);
  if (!result) goto remove_file;
  if (fread(result, 1, (size_t)length, file) != (size_t)length ||
      memchr(result, '\0', (size_t)length)) {
    free(result);
    result = NULL;
    goto remove_file;
  }
  /* Editors normally add a final newline. Keep embedded newlines. */
  while (length > 0 && (result[length - 1] == '\n' || result[length - 1] == '\r')) --length;
  result[length] = '\0';
remove_file:
  if (file) fclose(file);
  unlink(path);
done:
  if (!result) fputs("otium: could not read edited input; keeping original input\n", stderr);
  free(command);
  free(path);
  return result;
}

int ot_line_interactive(void) { return isatty(STDIN_FILENO) && isatty(STDOUT_FILENO); }

const char* ot_line_read(const char* prompt) {
  free(line);
  line = NULL;
  bestlineSetEditorCallback(edit_file);
  struct sigaction action = {0}, previous;
  action.sa_handler = reading_interrupt;
  sigemptyset(&action.sa_mask);
  sigaction(SIGINT, &action, &previous);
  errno = 0;
  const char* history = getenv("OTIUM_HISTORY");
  if (!history) history = "otium";
  do {
    free(line);
    if (idle_service && !ot_line_interactive()) service_poll(STDIN_FILENO, POLLIN, -1);
    line = ot_line_interactive() ? bestlineWithHistory(prompt, history) : bestline(NULL);
  } while (line && strcmp(prompt ? prompt : "", "..> ") && help_command(line));
  interrupted = !line && errno == EINTR;
  sigaction(SIGINT, &previous, NULL);
  if (interrupted) return "";
  return line;
}

void ot_line_close(void) {
  free(line);
  line = NULL;
  bestlineHistoryFree();
}
