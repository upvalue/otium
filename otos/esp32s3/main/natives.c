/* The procedures lib/board.ot is written with. They keep to numbers, strings
 * and lists; the module makes tables of them. */
#include "board.h"
#include "clock.h"
#include "connections.h"
#include "kernel.h"
#include "screen.h"
#include "wifi.h"

#include "bootloader_random.h"
#include "esp_random.h"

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

static ot_value wifi_result(ot_state* rt, const char* who, const char* error) {
  return error ? ot_native_error(rt, "%s: %s", who, error) : OT_NIL;
}

static ot_value native_wifi_join(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)data, (void)count;
  size_t name_length, length;
  const char *name = ot_string_data(args[0], &name_length),
             *password = ot_string_data(args[1], &length);
  if (!name || !password || strlen(name) != name_length || strlen(password) != length)
    return ot_native_error(rt, "wifi-join!: expected a name and a password");
  return wifi_result(rt, "wifi-join!", wifi_join(name, password));
}

static ot_value native_wifi_rejoin(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)data, (void)args, (void)count;
  return wifi_result(rt, "wifi-rejoin!", wifi_rejoin());
}

static ot_value native_wifi_forget(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)data, (void)args, (void)count;
  return wifi_result(rt, "wifi-forget!", wifi_forget());
}

static ot_value native_wifi_scan(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)data, (void)args, (void)count;
  return wifi_result(rt, "wifi-scan!", wifi_scan());
}

/* (%wifi-network index): (count name signal locked), or nil while scanning or
 * past the end. Asking for the first one collects the results. */
static ot_value native_wifi_network(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)data, (void)count;
  static wifi_network found[16];
  static int length;
  intptr_t i = ot_is_int(args[0]) ? ot_to_int(args[0]) : -1;
  if (i == 0) length = wifi_scan_results(found, sizeof found / sizeof found[0]);
  if (i < 0 || i >= length) return ot_bool(length >= 0);
  ot_value name = ot_make_string(rt, found[i].name, strlen(found[i].name));
  if (!name) return 0;
  ot_value items[] = {name, ot_int(found[i].signal), ot_bool(found[i].locked)};
  return ot_make_list(rt, items, 3);
}

/* (%wifi part): the status as a number, then the network's name, the address
 * and the problem, each a string or nil. */
static ot_value native_wifi(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)data, (void)count;
  char name[33], address[16];
  wifi_status status = wifi_state(name, address);
  intptr_t part = ot_is_int(args[0]) ? ot_to_int(args[0]) : 0;
  if (!part) return ot_int(status);
  const char* text = part == 1 ? name : part == 2 ? address : wifi_problem();
  return text && *text ? ot_make_string(rt, text, strlen(text)) : OT_NIL;
}

/* (random-number limit): from 0 up to limit, from the hardware generator,
 * which needs another source of noise while Wi-Fi is off. */
static ot_value native_random(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)data, (void)count;
  if (!ot_is_int(args[0]) || ot_to_int(args[0]) <= 0)
    return ot_native_error(rt, "random-number: expected a limit above 0");
  bool quiet = !wifi_started();
  if (quiet) bootloader_random_enable();
  uint32_t number = esp_random();
  if (quiet) bootloader_random_disable();
  return ot_int((intptr_t)(number % (uint32_t)ot_to_int(args[0])));
}

static ot_value native_profile_start(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)data, (void)args, (void)count;
  const char* error = profile_start();
  return error ? ot_native_error(rt, error) : OT_NIL;
}

static ot_value native_profile_stop(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)data, (void)args, (void)count;
  size_t length;
  char* text = profile_stop(&length);
  if (!text) return ot_native_error(rt, "profile-stop!: the profiler isn't running");
  ot_value result = ot_make_string(rt, text, length);
  free(text);
  return result;
}

static ot_value native_escape_wanted(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)rt, (void)data, (void)args, (void)count;
  return ot_bool(escape_wanted());
}

static ot_value native_escape_done(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)rt, (void)data, (void)args, (void)count;
  escape_done();
  return OT_NIL;
}

static ot_value native_clock_set(ot_state* rt, void* data, const ot_value* args, size_t count) {
  (void)rt, (void)data, (void)args, (void)count;
  return ot_bool(clock_is_set());
}

/* (%connection-memory): what is set aside for connections, as (free largest). */
static ot_value native_connection_memory(ot_state* rt, void* data, const ot_value* args,
                                         size_t count) {
  (void)data, (void)args, (void)count;
  size_t free, largest;
  connections_memory(&free, &largest);
  ot_value values[] = {ot_int((intptr_t)free), ot_int((intptr_t)largest)};
  return ot_make_list(rt, values, sizeof values / sizeof values[0]);
}

/* (%remove-directory! path), which has to be empty. */
static ot_value native_remove_directory(ot_state* rt, void* data, const ot_value* args,
                                        size_t count) {
  (void)data, (void)count;
  size_t length;
  const char* path = ot_string_data(args[0], &length);
  if (!path || strlen(path) != length)
    return ot_native_error(rt, "remove-directory!: expected a path");
  if (rmdir(path)) return ot_native_error(rt, "remove-directory!: it isn't an empty directory");
  return OT_NIL;
}

bool define_board_natives(ot_state* rt) {
  static const ot_native natives[] = {
      {"uptime", native_uptime, 0, 0, NULL},
      {"%boot", native_boot, 0, 0, NULL},
      {"%memory", native_memory, 0, 0, NULL},
      {"%history", native_history, 2, 2, NULL},
      {"watchdog!", native_watchdog, 1, 1, NULL},
      {"test-screen!", native_test_screen, 0, 0, NULL},
      {"touch", native_touch, 0, 0, NULL},
      {"wifi-join!", native_wifi_join, 2, 2, NULL},
      {"wifi-rejoin!", native_wifi_rejoin, 0, 0, NULL},
      {"wifi-forget!", native_wifi_forget, 0, 0, NULL},
      {"wifi-scan!", native_wifi_scan, 0, 0, NULL},
      {"%wifi-network", native_wifi_network, 1, 1, NULL},
      {"%wifi", native_wifi, 1, 1, NULL},
      {"random-number", native_random, 1, 1, NULL},
      {"escape-wanted?", native_escape_wanted, 0, 0, NULL},
      {"escape-done!", native_escape_done, 0, 0, NULL},
      {"%connection-memory", native_connection_memory, 0, 0, NULL},
      {"clock-set?", native_clock_set, 0, 0, NULL},
      {"%remove-directory!", native_remove_directory, 1, 1, NULL},
      {"profile-start!", native_profile_start, 0, 0, NULL},
      {"profile-stop!", native_profile_stop, 0, 0, NULL},
      {"crash-for-testing!", native_crash, 0, 0, NULL},
  };
  return ot_define_natives(rt, "board", natives, sizeof natives / sizeof natives[0]);
}
