/* What picolibc leaves to the platform: stdio over the console, and
 * clock_gettime. */
#define _POSIX_C_SOURCE 200809L
#include "kernel.h"

#include <errno.h>
#include <stdio.h>
#include <time.h>

/* picolibc's stdin, stdout and stderr all go to the console. */
static int stdio_put(char c, FILE* file) {
  (void)file;
  console_write(&c, 1);
  return (unsigned char)c;
}

static int stdio_get(FILE* file) {
  (void)file;
  return console_read_byte();
}

static FILE console = FDEV_SETUP_STREAM(stdio_put, stdio_get, NULL, _FDEV_SETUP_RW);
FILE* const stdin = &console;
FILE* const stdout = &console;
FILE* const stderr = &console;

/* picolibc declares clock_gettime but leaves it to the platform. Both clocks
 * count from boot: there is no battery-backed clock to read the date from. */
int clock_gettime(clockid_t clock, struct timespec* now) {
  if (clock != CLOCK_MONOTONIC && clock != CLOCK_REALTIME) {
    errno = EINVAL;
    return -1;
  }
  uint64_t ns = kernel_uptime_ns();
  now->tv_sec = (time_t)(ns / 1000000000u);
  now->tv_nsec = (long)(ns % 1000000000u);
  return 0;
}
