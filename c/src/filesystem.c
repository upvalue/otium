#include "internal.h"
#include <errno.h>
#if !defined(OTIUM_FREESTANDING) || defined(OTIUM_HOST_FILES)
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef OTIUM_FREESTANDING
/* No symbolic links. */
#define lstat stat
#endif

static bool path_valid(ot_value path) {
  return oti_kind(path, K_STRING) && !memchr(oti_bytes_data(path), 0, oti_bytes_length(path));
}

static int compare_names(const void* a, const void* b) {
  return strcmp((const char*)oti_bytes_data(*(const ot_value*)a),
                (const char*)oti_bytes_data(*(const ot_value*)b));
}

static ot_value directory(ot_state* rt, ot_value path) {
  DIR* dir = opendir((char*)oti_bytes_data(path));
  if (!dir) return oti_file_error(rt, "list-directory", path, errno);
  ot_value live[] = {path, OT_NIL, OT_NIL};
  oti_roots roots;
  oti_roots_push(&rt->heap, &roots, live, 3);
  live[1] = oti_alloc(rt, K_ARRAY, 1, OTI_BYTES(oti_array_obj, 1));
  int error = 0;
  bool ok = live[1] != 0;
  while (ok) {
    if (!ot_poll_interrupt(rt)) {
      ok = false;
      break;
    }
    errno = 0;
    struct dirent* entry = readdir(dir);
    if (!entry) {
      error = errno;
      break;
    }
    if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
    size_t count = oti_as_array(live[1])->length;
    if (count == UINT32_MAX) {
      oti_fail(rt, "directory too large");
      ok = false;
      break;
    }
    if (count == oti_as_array(live[1])->capacity) {
      size_t next = count ? count * 2 : 16;
      if (next > UINT32_MAX) next = UINT32_MAX;
      ot_value storage = oti_alloc(rt, K_ARRAY_DATA, (uint32_t)next, 0);
      if (!storage) {
        ok = false;
        break;
      }
      oti_array_obj* a = oti_as_array(live[1]);
      if (count)
        oti_copy_words(oti_as_array_data(storage)->items, oti_as_array_data(a->data)->items, count);
      a->data = storage;
      a->capacity = next;
    }
    live[2] = oti_text(rt, K_STRING, entry->d_name, strlen(entry->d_name));
    if (!live[2]) {
      ok = false;
      break;
    }
    oti_array_obj* a = oti_as_array(live[1]);
    oti_as_array_data(a->data)->items[a->length++] = live[2];
  }
  if (closedir(dir) && !error) error = errno;
  if (error) {
    oti_file_error(rt, "list-directory", live[0], error);
    ok = false;
  }
  if (ok) {
    oti_array_obj* a = oti_as_array(live[1]);
    if (a->length > 1)
      qsort(oti_as_array_data(a->data)->items, a->length, sizeof(ot_value), compare_names);
  }
  ot_value result = ok ? live[1] : 0;
  oti_roots_pop(&rt->heap, &roots);
  return result;
}

static ot_value metadata(ot_state* rt, const struct stat* st) {
  if (st->st_size < 0) return oti_fail(rt, "file size exceeds integer range");
#ifdef __APPLE__
  double modified = (double)st->st_mtimespec.tv_sec + st->st_mtimespec.tv_nsec / 1e9;
#else
  double modified = (double)st->st_mtim.tv_sec + st->st_mtim.tv_nsec / 1e9;
#endif
  const char* type = S_ISREG(st->st_mode)   ? ":file"
                     : S_ISDIR(st->st_mode) ? ":directory"
                                            : ":other";
  size_t table = rt->sp;
  oti_push(rt, oti_table_new(rt));
  bool ok = oti_push(rt, oti_name(rt, K_KEYWORD, type)) && oti_pop_field(rt, table, ":type") &&
            oti_push(rt, oti_integer(rt, st->st_size)) && oti_pop_field(rt, table, ":size") &&
            oti_push(rt, oti_float(rt, modified)) && oti_pop_field(rt, table, ":modified");
  rt->sp = table;
  return ok ? rt->stack[table] : 0;
}

#ifndef OTIUM_FREESTANDING
BUILTIN(filesystem_current_directory) {
  char local[256];
  if (getcwd(local, sizeof(local))) return oti_text(rt, K_STRING, local, strlen(local));
  if (errno != ERANGE) return oti_file_error(rt, "current-directory", OT_NIL, errno);
  size_t size = sizeof(local) * 2;
  char* buffer = NULL;
  for (;;) {
    buffer = malloc(size);
    if (!buffer) return oti_fail(rt, "out of host memory");
    if (getcwd(buffer, size)) break;
    int error = errno;
    free(buffer);
    if (error != ERANGE) return oti_file_error(rt, "current-directory", OT_NIL, error);
    if (size > SIZE_MAX / 2) return oti_fail(rt, "directory path too long");
    size *= 2;
  }
  ot_value result = oti_text(rt, K_STRING, buffer, strlen(buffer));
  free(buffer);
  return result;
}

#endif

/* Whether every argument is a path. */
static bool filesystem_paths(ot_state* rt, const oti_builtin_def* self, size_t first,
                             size_t count) {
  for (size_t i = 0; i < count; i++)
    if (!path_valid(rt->stack[first + i]))
      return oti_type_error(rt, self->name, "a path without NUL", rt->stack[first + i]);
  return true;
}

/* The result of a call that returns zero or sets errno. */
static ot_value filesystem_done(ot_state* rt, const char* op, ot_value path, int result) {
  return result ? oti_file_error(rt, op, path, errno) : OT_NIL;
}

/* file-exists?, and with S_IFLNK file-symbolic-link?, which doesn't follow. */
BUILTIN(filesystem_file_test) {
  if (!filesystem_paths(rt, self, first, count)) return 0;
  const char* path = (char*)oti_bytes_data(rt->stack[first]);
  struct stat st;
  if (self->op ? lstat(path, &st) : stat(path, &st)) {
    int error = errno;
    if (error == ENOENT || error == ENOTDIR) return OT_FALSE;
    return oti_file_error(rt, self->name, rt->stack[first], error);
  }
  return ot_bool(!self->op || S_ISLNK(st.st_mode));
}

BUILTIN(filesystem_file_info) {
  if (!filesystem_paths(rt, self, first, count)) return 0;
  ot_value path = rt->stack[first];
  struct stat st;
  if (stat((char*)oti_bytes_data(path), &st)) return oti_file_error(rt, "file-info", path, errno);
  return metadata(rt, &st);
}

BUILTIN(filesystem_list_directory) {
  if (!filesystem_paths(rt, self, first, count)) return 0;
  return directory(rt, rt->stack[first]);
}

BUILTIN(filesystem_delete_file) {
  if (!filesystem_paths(rt, self, first, count)) return 0;
  ot_value path = rt->stack[first];
  const char* name = (char*)oti_bytes_data(path);
  if (!unlink(name)) return OT_NIL;
  /* macOS reports a directory as EPERM, which POSIX allows; Linux says EISDIR. */
  int error = errno;
  struct stat st;
  if (error == EPERM && !lstat(name, &st) && S_ISDIR(st.st_mode)) error = EISDIR;
  return oti_file_error(rt, "delete-file", path, error);
}

BUILTIN(filesystem_rename_file) {
  if (!filesystem_paths(rt, self, first, count)) return 0;
  ot_value from = rt->stack[first], to = rt->stack[first + 1];
  int result = rename((char*)oti_bytes_data(from), (char*)oti_bytes_data(to));
  return filesystem_done(rt, "rename-file", from, result);
}

BUILTIN(filesystem_make_directory) {
  if (!filesystem_paths(rt, self, first, count)) return 0;
  ot_value path = rt->stack[first];
  mode_t mode = self->op ? 0700 : 0777;
  return filesystem_done(rt, "make-directory", path, mkdir((char*)oti_bytes_data(path), mode));
}

#ifndef OTIUM_FREESTANDING
/* (%real-path path): absolute, with every symbolic link followed. */
BUILTIN(filesystem_real_path) {
  if (!filesystem_paths(rt, self, first, count)) return 0;
  char* resolved = realpath((char*)oti_bytes_data(rt->stack[first]), NULL);
  if (!resolved) return oti_file_error(rt, "real-path", rt->stack[first], errno);
  ot_value result = oti_text(rt, K_STRING, resolved, strlen(resolved));
  free(resolved);
  return result;
}

/* Whether this user may run path, or for a directory, look inside. */
BUILTIN(filesystem_executable) {
  if (!filesystem_paths(rt, self, first, count)) return 0;
  return ot_bool(!access((char*)oti_bytes_data(rt->stack[first]), X_OK));
}

/* (%make-temporary-file prefix): make an empty file that only this user can
 * open, and return its path, which is prefix and six more characters. */
BUILTIN(filesystem_temporary_file) {
  if (!filesystem_paths(rt, self, first, count)) return 0;
  static const char marks[] = "XXXXXX";
  size_t length = oti_bytes_length(rt->stack[first]);
  char local[256];
  char* path = length + sizeof(marks) <= sizeof(local) ? local : malloc(length + sizeof(marks));
  if (!path) return oti_fail(rt, "out of host memory");
  memcpy(path, oti_bytes_data(rt->stack[first]), length);
  memcpy(path + length, marks, sizeof(marks));
  int fd = mkstemp(path);
  int error = errno;
  if (fd >= 0) close(fd);
  ot_value result = fd < 0 ? oti_file_error(rt, "make-temporary-file", rt->stack[first], error)
                           : oti_text(rt, K_STRING, path, strlen(path));
  if (path != local) free(path);
  return result;
}

#endif
#endif

#ifdef OTIUM_FREESTANDING
/* Without an operating system the only files are the I/O host's, which has no
 * metadata or directory calls, so these fail as unsupported. With
 * OTIUM_HOST_FILES some of them are the C library's. */
BUILTIN(unsupported) {
  return oti_file_error(rt, self->name, count ? rt->stack[first] : OT_NIL, ENOSYS);
}

#ifndef OTIUM_HOST_FILES
#define S_IFLNK 1
#define filesystem_file_test unsupported
#define filesystem_delete_file unsupported
#define filesystem_rename_file unsupported
#define filesystem_file_info unsupported
#define filesystem_list_directory unsupported
#define filesystem_make_directory unsupported
#endif
#define filesystem_current_directory unsupported
#define filesystem_real_path unsupported
#define filesystem_executable unsupported
#define filesystem_temporary_file unsupported
#endif

const oti_builtin_def oti_filesystem_builtins[] = {
    {"file-exists?", 1, 1, filesystem_file_test, .op = 0},
    {"delete-file", 1, 1, filesystem_delete_file},
    {"rename-file", 2, 2, filesystem_rename_file},
    {"file-info", 1, 1, filesystem_file_info},
    {"list-directory", 1, 1, filesystem_list_directory},
    {"make-directory", 1, 1, filesystem_make_directory},
    {"file-symbolic-link?", 1, 1, filesystem_file_test, .op = S_IFLNK},
    {"current-directory", 0, 0, filesystem_current_directory},
    /* lib/otium/file.ot has the rest of otium.file. */
    {"otium.file/%make-private-directory", 1, 1, filesystem_make_directory, .op = 1},
    {"otium.file/%real-path", 1, 1, filesystem_real_path},
    {"otium.file/%executable?", 1, 1, filesystem_executable},
    {"otium.file/%make-temporary-file", 1, 1, filesystem_temporary_file},
    {0},
};
