/* The runtime's I/O host: the console, and the read-only files built into the
 * kernel image. */
#include "otium.h"
#include "files.h"
#include "kernel.h"

#include <errno.h>
#include <string.h>

/* Writes path as an absolute path without ".", ".." or repeated slashes,
 * relative to the root since that is the only working directory. */
static bool resolve(const char* path, char* out, size_t capacity) {
  size_t length = 0;
  while (*path != '\0') {
    while (*path == '/') path++;
    const char* end = path;
    while (*end != '\0' && *end != '/') end++;
    size_t part = (size_t)(end - path);
    if (part == 0 || (part == 1 && path[0] == '.')) {
    } else if (part == 2 && path[0] == '.' && path[1] == '.') {
      while (length > 0 && out[length - 1] != '/') length--;
      if (length > 0) length--;
    } else {
      if (length + 1 + part + 1 > capacity) return false;
      out[length++] = '/';
      memcpy(out + length, path, part);
      length += part;
    }
    path = end;
  }
  if (length == 0) out[length++] = '/';
  out[length] = '\0';
  return true;
}

static const embedded_file* find_file(const char* path) {
  char resolved[256];
  if (!resolve(path, resolved, sizeof resolved)) return NULL;
  for (size_t i = 0; i < embedded_file_count; i++)
    if (strcmp(embedded_files[i].path, resolved) == 0) return &embedded_files[i];
  return NULL;
}

/* A directory is any prefix of a file's path that ends at a slash. */
static bool is_directory(const char* path) {
  char resolved[256];
  if (!resolve(path, resolved, sizeof resolved)) return false;
  size_t length = strcmp(resolved, "/") == 0 ? 0 : strlen(resolved);
  for (size_t i = 0; i < embedded_file_count; i++) {
    const char* file = embedded_files[i].path;
    if (strncmp(file, resolved, length) == 0 && file[length] == '/') return true;
  }
  return false;
}

/* Handles 0, 1 and 2 are the console; open files start after them. */
#define FIRST_FILE_HANDLE 3

static struct {
  const embedded_file* file;
  size_t offset;
} open_files[16];

static int io_open(void* data, const char* path, unsigned flags, intptr_t* handle) {
  (void)data;
  const embedded_file* file = find_file(path);
  if (file == NULL) {
    if (is_directory(path)) return EISDIR;
    return flags & OT_IO_WRITE ? EROFS : ENOENT;
  }
  if (flags & OT_IO_WRITE) return EROFS;
  for (size_t i = 0; i < sizeof open_files / sizeof open_files[0]; i++) {
    if (open_files[i].file != NULL) continue;
    open_files[i].file = file;
    open_files[i].offset = 0;
    *handle = (intptr_t)(FIRST_FILE_HANDLE + i);
    return 0;
  }
  return EMFILE;
}

static bool open_file(intptr_t handle, size_t* index) {
  if (handle < FIRST_FILE_HANDLE) return false;
  *index = (size_t)(handle - FIRST_FILE_HANDLE);
  return *index < sizeof open_files / sizeof open_files[0] && open_files[*index].file != NULL;
}

static long io_read(void* data, intptr_t handle, uint8_t* bytes, size_t length) {
  (void)data;
  size_t index;
  if (open_file(handle, &index)) {
    const embedded_file* file = open_files[index].file;
    size_t left = file->length - open_files[index].offset;
    if (length > left) length = left;
    memcpy(bytes, file->data + open_files[index].offset, length);
    open_files[index].offset += length;
    return (long)length;
  }
  if (handle != 0) return -EBADF;
  if (length == 0) return 0;
  /* One byte at a time, so the standard input port never reads ahead of the
   * line editor. ^D is end of input. */
  int c = console_read_byte();
  if (c < 0) return -EINTR;
  if (c == 0x04) return 0;
  bytes[0] = (uint8_t)(c == '\r' ? '\n' : c);
  return 1;
}

static long io_write(void* data, intptr_t handle, const uint8_t* bytes, size_t length) {
  (void)data;
  if (handle != 1 && handle != 2) return -EBADF;
  console_write((const char*)bytes, length);
  return (long)length;
}

static int io_close(void* data, intptr_t handle) {
  (void)data;
  size_t index;
  if (open_file(handle, &index)) open_files[index].file = NULL;
  return 0;
}

const ot_io_host kernel_io_host = {io_open, io_read, io_write, io_close, NULL};
