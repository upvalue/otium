/* The procedures lib/board.ot is written with. They keep to numbers, strings
 * and lists; the module makes tables of them. */
#include "board.h"
#include "kernel.h"
#include "screen.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static ot_value native_uptime(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)rt, (void)data, (void)args, (void)count;
  /* Seconds, since milliseconds would pass the largest integer in 12 days. */
  return ot_int((intptr_t)(kernel_uptime_ns() / 1000000000u));
}

static ot_value native_boot(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)data, (void)args, (void)count;
  /* The string is the only allocation before ot_make_list, which roots it. */
  ot_value reason = ot_make_string(rt, this_boot.reason, strlen(this_boot.reason));
  if (!reason) return 0;
  ot_value items[] = {
      reason,
      ot_bool(this_boot.crashed),
      ot_int((intptr_t)this_boot.boots),
      ot_int((intptr_t)this_boot.failures),
      ot_int((intptr_t)this_boot.previous_uptime),
      ot_bool(this_boot.safe_mode),
  };
  return ot_make_list(rt, items, sizeof items / sizeof items[0]);
}

/* How much of the free memory is outside the largest free block. */
static ot_value fragmented(uint32_t free_bytes, uint32_t largest) {
  return ot_int(free_bytes ? 100 - (intptr_t)((uint64_t)largest * 100 / free_bytes) : 0);
}

static ot_value sample_list(ot_state* rt, const memory_sample* s) {
  ot_value items[] = {
      ot_int((intptr_t)s->uptime),
      ot_int((intptr_t)s->internal_free),
      ot_int((intptr_t)s->internal_largest),
      ot_int((intptr_t)s->internal_lowest),
      fragmented(s->internal_free, s->internal_largest),
      ot_int((intptr_t)s->psram_free),
      ot_int((intptr_t)s->psram_largest),
      ot_int((intptr_t)s->psram_lowest),
      fragmented(s->psram_free, s->psram_largest),
      ot_int((intptr_t)s->heap_used),
      ot_int((intptr_t)s->heap_capacity),
      ot_int((intptr_t)s->collections),
      /* How much of the blocks in use holds nothing, as of the last collection. */
      fragmented(s->heap_swept, s->heap_live_lines),
  };
  return ot_make_list(rt, items, sizeof items / sizeof items[0]);
}

static ot_value native_memory(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)data, (void)args, (void)count;
  memory_sample sample;
  monitor_sample(&sample);
  return sample_list(rt, &sample);
}

static ot_value native_history(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)data, (void)count;
  memory_sample sample;
  if (!ot_is_int(args[1]) || ot_to_int(args[1]) < 0)
    return ot_native_error(rt, "%%history: expected an index");
  if (!monitor_history(args[0] != OT_FALSE, (size_t)ot_to_int(args[1]), &sample)) return OT_NIL;
  return sample_list(rt, &sample);
}

static ot_value native_watchdog(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)data, (void)count;
  if (!ot_is_int(args[0]) || ot_to_int(args[0]) < 0 || ot_to_int(args[0]) > 86400)
    return ot_native_error(rt, "watchdog!: expected seconds, from 0 to 86400");
  monitor_watchdog((uint32_t)ot_to_int(args[0]));
  return OT_NIL;
}

static ot_value native_delete(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)data, (void)count;
  size_t length;
  const char* path = ot_string_data(args[0], &length);
  if (!path || strlen(path) != length) return ot_native_error(rt, "delete-file!: expected a path");
  if (unlink(path)) return ot_native_error(rt, "delete-file!: %s: %s", path, strerror(errno));
  return OT_NIL;
}

static ot_value native_crash(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)rt, (void)data, (void)args, (void)count;
  abort();
}

/* Red, green, blue and grey bands, each from dark to light, in a white border
 * a few pixels wide: enough to see a swapped colour or a shifted picture. */
static void draw_test(uint16_t* pixels) {
  for (int y = 0; y < SCREEN_HEIGHT; y++)
    for (int x = 0; x < SCREEN_WIDTH; x++) {
      int level = x * 31 / (SCREEN_WIDTH - 1), band = y * 4 / SCREEN_HEIGHT;
      bool border = x < 4 || y < 4 || x >= SCREEN_WIDTH - 4 || y >= SCREEN_HEIGHT - 4;
      int red = band == 0 || band == 3 ? level << 11 : 0;
      int green = band == 1 || band == 3 ? level << 6 : 0;
      int blue = band >= 2 ? level : 0;
      *pixels++ = (uint16_t)(border ? 0xffff : red | green | blue);
    }
}

static ot_value native_test_screen(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)data, (void)args, (void)count;
  const char* error = screen_start();
  if (error) return ot_native_error(rt, "test-screen!: %s", error);
  draw_test(screen_back_buffer());
  screen_present();
  if (!screen_backlight(true)) return ot_native_error(rt, "test-screen!: no backlight");
  return OT_NIL;
}

static ot_value native_touch(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)data, (void)args, (void)count;
  int x, y;
  if (!screen_touch(&x, &y)) return OT_NIL;
  ot_value items[] = {ot_int(x), ot_int(y)};
  return ot_make_list(rt, items, 2);
}

bool define_board_natives(ot_state* rt) {
  static const ot_native natives[] = {
      {"uptime", native_uptime, 0, 0, NULL},
      {"%boot", native_boot, 0, 0, NULL},
      {"%memory", native_memory, 0, 0, NULL},
      {"%history", native_history, 2, 2, NULL},
      {"watchdog!", native_watchdog, 1, 1, NULL},
      {"delete-file!", native_delete, 1, 1, NULL},
      {"test-screen!", native_test_screen, 0, 0, NULL},
      {"touch", native_touch, 0, 0, NULL},
      {"crash-for-testing!", native_crash, 0, 0, NULL},
  };
  return ot_define_natives(rt, "board", natives, sizeof natives / sizeof natives[0]);
}
