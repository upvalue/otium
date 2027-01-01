/* The screen after a crash. ESP-IDF writes a dump of the C side to flash as the
 * board goes down. Then this notes where Otium code was, in memory that a
 * restart leaves alone, and shows both once the board is up again. */
#include "crash.h"
#include "board.h"
#include "draw.h"
#include "files.h"
#include "screen.h"

#include "esp_attr.h"
#include "esp_core_dump.h"
#include "esp_memory_utils.h"
#include "esp_private/cache_utils.h"
#include "esp_private/panic_internal.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NOTE_MAGIC 0x63726173u
#define PLACES 10
/* Seconds until the board starts again by itself. */
#define WAIT 30

static RTC_NOINIT_ATTR struct {
  uint32_t magic, count;
  char reason[96];

  struct {
    char name[40], path[56];
    uint32_t offset;
  } places[PLACES];
} note;

static const ot_state* watched;

void crash_watch(const ot_state* rt) { watched = rt; }

/* The end of a long string says more than its start. */
static void copy_end(char* out, size_t size, const char* text) {
  size_t length = text ? strlen(text) : 0;
  strlcpy(out, length < size ? (text ? text : "") : text + length - size + 1, size);
}

void __real_esp_core_dump_write(panic_info_t* info);

/* Runs in the panic handler, after the dump is safe. If this fails too, the
 * board restarts without a note. */
void __wrap_esp_core_dump_write(panic_info_t* info) {
  note.magic = 0;
  __real_esp_core_dump_write(info);
  /* Without the cache there is no reading PSRAM or flash. */
  if (!spi_flash_cache_enabled()) return;
  note.count = 0;
  strlcpy(note.reason, info->reason ? info->reason : "", sizeof note.reason);
  note.magic = NOTE_MAGIC;
  if (!watched) return;
  static ot_place places[PLACES];
  size_t count = ot_stack_trace(watched, places, PLACES);
  for (size_t i = 0; i < count; i++) {
    copy_end(note.places[i].name, sizeof note.places[i].name, places[i].name);
    copy_end(note.places[i].path, sizeof note.places[i].path, places[i].path);
    note.places[i].offset = places[i].offset;
    note.count = i + 1;
  }
}

/* --- After the restart ------------------------------------------------------- */

static unsigned count_lines(const char* text, size_t length) {
  unsigned lines = 0;
  for (size_t i = 0; i < length; i++) lines += text[i] == '\n';
  return lines;
}

/* The line an offset in a file is on, or 0. */
static unsigned line_of(const char* path, uint32_t offset) {
  for (size_t i = 0; i < embedded_file_count; i++) {
    if (strcmp(embedded_files[i].path, path)) continue;
    if (offset > embedded_files[i].length) return 0;
    return count_lines((const char*)embedded_files[i].data, offset) + 1;
  }
  FILE* file = fopen(path, "rb");
  if (!file) return 0;
  unsigned line = 1;
  char part[256];
  while (offset) {
    size_t n = fread(part, 1, offset < sizeof part ? offset : sizeof part, file);
    if (!n) break;
    line += count_lines(part, n);
    offset -= n;
  }
  fclose(file);
  return offset ? 0 : line;
}

/* The place in Otium code as text. */
static void name_place(char* out, size_t size, size_t i) {
  const char *name = note.places[i].name, *path = note.places[i].path;
  if (!*name) name = "top level";
  if (*path) snprintf(out, size, "%-30s %s:%u", name, path, line_of(path, note.places[i].offset));
  else snprintf(out, size, "%-30s typed in", name);
}

static const uint16_t BACKGROUND = 0x1083, TEXT = 0xdf3e, MUTED = 0x8c92, WARNING = 0xfcd1,
                      BUTTON = 0x29ea;

typedef struct {
  int x, y, width, height;
  const char* text;
} button;

static const button start_again = {28, 404, 250, 56, "Start again"},
                    start_safely = {294, 404, 300, 56, "Start without the app"};

static bool inside(const button* b, int x, int y) {
  return x >= b->x && x < b->x + b->width && y >= b->y && y < b->y + b->height;
}

static void draw_button(uint16_t* pixels, const button* b) {
  draw_fill(pixels, b->x, b->y, b->width, b->height, BUTTON);
  draw_text(pixels, b->x + 18, b->y + 35, 20, TEXT, b->text);
}

static void describe(char* out, size_t size) {
  char reason[200] = "";
  if (note.magic == NOTE_MAGIC && esp_core_dump_image_check() == ESP_OK)
    esp_core_dump_get_panic_reason(reason, sizeof reason);
  if (!reason[0] && note.magic == NOTE_MAGIC) strlcpy(reason, note.reason, sizeof reason);
  strlcpy(out, reason[0] ? reason : this_boot.reason, size);
}

/* Draws text over as many lines as it takes, and returns where the next goes. */
static int draw_wrapped(uint16_t* pixels, int y, int size, uint16_t color, const char* text) {
  char line[80];
  size_t width = (size_t)((SCREEN_WIDTH - 56) * 10 / (size * 6));
  if (width >= sizeof line) width = sizeof line - 1;
  for (int rows = 0; *text && rows < 3; rows++) {
    size_t n = strlen(text) < width ? strlen(text) : width;
    memcpy(line, text, n);
    line[n] = 0;
    draw_text(pixels, 28, y, size, color, line);
    text += n;
    y += size * 3 / 2;
  }
  return y;
}

static void draw(int seconds) {
  uint16_t* pixels = screen_back_buffer();
  char line[200];
  draw_fill(pixels, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, BACKGROUND);
  draw_text(pixels, 28, 50, 30, WARNING, "otos crashed and restarted");
  describe(line, sizeof line);
  int y = draw_wrapped(pixels, 84, 17, TEXT, line);
  if (note.magic == NOTE_MAGIC && note.count) {
    y += 8;
    draw_text(pixels, 28, y, 15, MUTED, "Otium was in");
    for (size_t i = 0; i < note.count && i < PLACES && y < 300; i++) {
      y += 21;
      name_place(line, sizeof line, i);
      draw_text(pixels, 28, y, 15, TEXT, line);
    }
    y += 21;
  }
  esp_core_dump_summary_t* summary = malloc(sizeof *summary);
  if (summary && note.magic == NOTE_MAGIC && esp_core_dump_get_summary(summary) == ESP_OK) {
    int n = snprintf(line, sizeof line, "C, task %s:", summary->exc_task);
    for (uint32_t i = 0; i < summary->exc_bt_info.depth && i < 12; i++)
      n += snprintf(line + n, sizeof line - n, " %lx", (unsigned long)summary->exc_bt_info.bt[i]);
    draw_wrapped(pixels, y + 8, 13, MUTED, line);
  }
  free(summary);
  draw_button(pixels, &start_again);
  draw_button(pixels, &start_safely);
  if (seconds >= 0) {
    snprintf(line, sizeof line, "%d s", seconds);
    draw_text(pixels, 620, 439, 20, MUTED, line);
  }
  draw_text(pixels, 28, 388, 13, MUTED,
            seconds >= 0 ? "Starts again by itself. Touch anywhere else to stop the clock."
                         : "`just esp32s3-crash PORT` on a computer names the C functions.");
  screen_present();
}

void crash_screen(void) {
  if (!this_boot.crashed || screen_start() || !draw_start()) return;
  draw(WAIT);
  screen_backlight(true);
  int seconds = WAIT;
  TickType_t start = xTaskGetTickCount();
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(30));
    int x, y;
    if (screen_touch(&x, &y)) {
      if (inside(&start_again, x, y)) break;
      if (inside(&start_safely, x, y)) {
        this_boot.safe_mode = true;
        break;
      }
      if (seconds >= 0) draw(seconds = -1);
    }
    if (seconds < 0) continue;
    int left = WAIT - (int)((xTaskGetTickCount() - start) / configTICK_RATE_HZ);
    if (left <= 0) break;
    if (left != seconds) draw(seconds = left);
  }
  draw_stop();
}

void crash_report(void) {
  if (note.magic != NOTE_MAGIC) return;
  for (size_t i = 0; i < note.count && i < PLACES; i++) {
    char line[160];
    name_place(line, sizeof line, i);
    printf("otos:   in %s\n", line);
  }
  note.magic = 0;
}
