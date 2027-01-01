#include "internal.h"
#include <stdint.h>
#include <time.h>

#define JIFFIES_PER_SECOND 1000000000

BUILTIN(time_current_jiffy) {
  struct timespec now;
  if (clock_gettime(CLOCK_MONOTONIC, &now)) return oti_fail(rt, "cannot read clock");
  uintmax_t limit = INT64_MAX, part = (uintmax_t)now.tv_nsec;
  if (now.tv_sec < 0 || now.tv_nsec < 0 ||
      (uintmax_t)now.tv_sec > (limit - part) / JIFFIES_PER_SECOND) {
    return oti_fail(rt, "monotonic clock exceeds integer range");
  }
  return oti_integer(rt, (int64_t)((uintmax_t)now.tv_sec * JIFFIES_PER_SECOND + part));
}

BUILTIN(time_jiffies_second) { return ot_int(JIFFIES_PER_SECOND); }

BUILTIN(time_current_second) {
  struct timespec now;
  if (clock_gettime(CLOCK_REALTIME, &now)) return oti_fail(rt, "cannot read clock");
  return oti_float(rt, (double)now.tv_sec + (double)now.tv_nsec / 1e9);
}

const oti_builtin_def oti_time_builtins[] = {
    {"current-jiffy", 0, 0, time_current_jiffy},
    {"jiffies-per-second", 0, 0, time_jiffies_second},
    {"current-second", 0, 0, time_current_second},
    {0},
};
