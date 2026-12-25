// Unix sockets for manse.websocket, whose address layout, flags and options
// differ between platforms, and a byte search for manse.rex.

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

// A descriptor connected to the socket at path, or -errno.
int manse_socket_connect(const char* path) {
  struct sockaddr_un address = {.sun_family = AF_UNIX};
  if (strlen(path) >= sizeof address.sun_path) return -ENAMETOOLONG;
  strcpy(address.sun_path, path);
  int fd = socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0) return -errno;
  fcntl(fd, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
  int yes = 1;
  setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
#endif
  // Sends happen on the UI thread, so a stuck server fails them instead of
  // holding it up for good.
  struct timeval limit = {.tv_sec = 1};
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof limit);
  if (connect(fd, (struct sockaddr*)&address, sizeof address) < 0) {
    int saved = errno;
    close(fd);
    return -saved;
  }
  return fd;
}

// Send all of data. Returns 0 or -errno.
int manse_socket_send(int fd, const uint8_t* data, size_t size) {
  while (size > 0) {
    ssize_t n = send(fd, data, size, MSG_NOSIGNAL);
    if (n < 0 && errno == EINTR) continue;
    if (n < 0) return -errno;
    data += n;
    size -= (size_t)n;
  }
  return 0;
}

// The offset of the first needle in data at or after from. When there is
// none, the offset where a needle cut off by the end of data starts, encoded
// as -1 - offset; that is -1 - size when no part of one is there.
long manse_find(const uint8_t* data, size_t size, size_t from, const uint8_t* needle, size_t length) {
  size_t at = from;
  while (at < size) {
    const uint8_t* p = memchr(data + at, needle[0], size - at);
    if (!p) break;
    at = (size_t)(p - data);
    size_t left = size - at;
    if (memcmp(p, needle, left < length ? left : length) == 0) return left < length ? -1 - (long)at : (long)at;
    at++;
  }
  return -1 - (long)size;
}

void manse_copy(uint8_t* to, const uint8_t* from, size_t size) {
  memmove(to, from, size);
}
