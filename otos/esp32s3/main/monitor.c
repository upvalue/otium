/* Keeps track of the board over time: how long it has run, why it restarted,
 * and how memory is used and fragmented. A task on the system's CPU does this
 * once a second, so it goes on while Otium code is busy. */
#include "board.h"
#include "kernel.h"

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs.h"

#include <stdio.h>
#include <stdlib.h>

/* Crashing this many times in a row within QUICK seconds of starting means
 * the startup program is probably at fault. */
#define FAILURE_LIMIT 3
#define QUICK 60
/* How often uptime goes to flash, in seconds. Flash wears out, slowly. */
#define SAVE_INTERVAL 600

/* Every ten seconds for an hour, and every quarter of an hour for a month. */
#define HOUR_SAMPLES 360
#define HOUR_INTERVAL 10
#define MONTH_SAMPLES 2880
#define MONTH_INTERVAL 900

#define RECORD_MAGIC 0x6f746f73u

/* Not cleared by a restart or a crash, and garbage after losing power. */
static RTC_NOINIT_ATTR struct {
  uint32_t magic, uptime, stop, check;
} run_record;

/* Survives losing power. */
typedef struct {
  uint32_t boots, failures, uptime;
} saved_record;

static saved_record saved;

boot_info this_boot;

typedef struct {
  memory_sample* samples;
  size_t capacity, count, next;
} history;

static history hour, month;
static const ot_state* watched;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
/* Uptime in seconds when the watchdog bites, or 0. */
static volatile uint32_t deadline;

/* When Otium started. The crash screen can wait for minutes before that, which
 * mustn't make a crash at startup look like one after a long run. */
static uint32_t run_start;

static uint32_t uptime(void) { return (uint32_t)(kernel_uptime_ns() / 1000000000u) - run_start; }

static void write_run_record(uint32_t seconds, uint32_t stop) {
  run_record.magic = RECORD_MAGIC;
  run_record.uptime = seconds;
  run_record.stop = stop;
  run_record.check = RECORD_MAGIC ^ seconds ^ stop;
}

static void save(void) {
  nvs_handle_t handle;
  esp_err_t error = nvs_open("otos", NVS_READWRITE, &handle);
  if (error == ESP_OK) {
    error = nvs_set_blob(handle, "record", &saved, sizeof saved);
    if (error == ESP_OK) error = nvs_commit(handle);
    nvs_close(handle);
  }
  if (error != ESP_OK) printf("otos: cannot save the boot record: %s\n", esp_err_to_name(error));
}

static void load(void) {
  nvs_handle_t handle;
  size_t size = sizeof saved;
  if (nvs_open("otos", NVS_READONLY, &handle) != ESP_OK) return;
  if (nvs_get_blob(handle, "record", &saved, &size) != ESP_OK || size != sizeof saved)
    saved = (saved_record){0};
  nvs_close(handle);
}

static const char* reset_reason(stop_kind stop, bool* crashed) {
  *crashed = true;
  switch (esp_reset_reason()) {
    case ESP_RST_SW:
      if (stop == STOP_FAILURE) return "failure";
      if (stop == STOP_ESCAPE) {
        *crashed = false;
        return "escape";
      }
      *crashed = stop != STOP_PLANNED;
      return *crashed ? "unknown" : "restart";
    case ESP_RST_PANIC: return stop == STOP_WATCHDOG ? "watchdog" : "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "system-hang";
    case ESP_RST_BROWNOUT:
    case ESP_RST_PWR_GLITCH: return "low-voltage";
    case ESP_RST_CPU_LOCKUP: return "crash";
    default: break;
  }
  *crashed = false;
  /* The RESET button looks the same as power coming on. */
  return esp_reset_reason() == ESP_RST_POWERON ? "power-on" : "external";
}

void monitor_boot(void) {
  load();
  bool kept = run_record.magic == RECORD_MAGIC &&
              run_record.check == (RECORD_MAGIC ^ run_record.uptime ^ run_record.stop);
  stop_kind stop = kept ? (stop_kind)run_record.stop : STOP_NONE;
  this_boot.reason = reset_reason(stop, &this_boot.crashed);
  this_boot.previous_uptime = kept ? run_record.uptime : saved.uptime;
  bool quick = this_boot.crashed && this_boot.previous_uptime < QUICK;
  saved.failures = quick ? saved.failures + 1 : 0;
  saved.boots++;
  saved.uptime = 0;
  this_boot.boots = saved.boots;
  this_boot.failures = saved.failures;
  this_boot.safe_mode = saved.failures >= FAILURE_LIMIT;
  write_run_record(0, STOP_NONE);
  save();
}

void monitor_run(void) { run_start += uptime(); }

void monitor_stopping(stop_kind stop) {
  deadline = 0;
  uint32_t now = uptime();
  write_run_record(now, stop);
  saved.uptime = now;
  save();
}

void monitor_watchdog(uint32_t seconds) { deadline = seconds ? uptime() + seconds + 1 : 0; }

/* The largest free block, to within 1 KB. heap_caps_get_largest_free_block goes
 * through the whole heap with interrupts off, which takes 8 ms, and the screen
 * shows it: its interrupt has to come every half a millisecond. Trying sizes
 * takes longer, but never holds anything up. */
static uint32_t largest_block(uint32_t free_bytes, uint32_t kind) {
  uint32_t fits = 0, too_large = free_bytes / 1024 + 1;
  while (too_large - fits > 1) {
    uint32_t middle = fits + (too_large - fits) / 2;
    void* block = heap_caps_malloc(middle * 1024, kind);
    heap_caps_free(block);
    if (block) fits = middle;
    else too_large = middle;
  }
  return fits * 1024;
}

static uint32_t lower(uint32_t* lowest, uint32_t kind) {
  uint32_t now = heap_caps_get_minimum_free_size(kind);
  if (now < *lowest) *lowest = now;
  return *lowest;
}

void monitor_sample(memory_sample* out) {
  /* Trying sizes lowers the least that has been free, which ESP-IDF keeps. So
   * that is read first and kept here, and starts again afterwards. */
  static uint32_t internal_lowest = UINT32_MAX, psram_lowest = UINT32_MAX;
  static StaticSemaphore_t storage;
  static SemaphoreHandle_t sampling;
  taskENTER_CRITICAL(&lock);
  if (!sampling) sampling = xSemaphoreCreateMutexStatic(&storage);
  taskEXIT_CRITICAL(&lock);
  xSemaphoreTake(sampling, portMAX_DELAY);
  const uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT, psram = MALLOC_CAP_SPIRAM;
  uint32_t lowest_internal = lower(&internal_lowest, internal);
  uint32_t lowest_psram = lower(&psram_lowest, psram);
  uint32_t internal_free = heap_caps_get_free_size(internal);
  uint32_t psram_free = heap_caps_get_free_size(psram);
  *out = (memory_sample){
      .uptime = uptime(),
      .internal_free = internal_free,
      .internal_largest = largest_block(internal_free, internal),
      .internal_lowest = lowest_internal,
      .psram_free = psram_free,
      .psram_largest = largest_block(psram_free, psram),
      .psram_lowest = lowest_psram,
  };
  heap_caps_monitor_local_minimum_free_size_start();
  xSemaphoreGive(sampling);
  if (!watched) return;
  /* Counters only, each read whole, so it doesn't matter that Otium may be
   * changing them on the other CPU. */
  ot_stats stats = ot_get_stats(watched);
  out->heap_used = stats.heap_used;
  out->heap_capacity = stats.heap_capacity;
  out->heap_swept = stats.heap_swept_bytes;
  out->heap_live_lines = stats.heap_live_line_bytes;
  out->collections = stats.collections;
}

static void remember(history* h, const memory_sample* sample) {
  if (!h->samples) return;
  taskENTER_CRITICAL(&lock);
  h->samples[h->next] = *sample;
  h->next = (h->next + 1) % h->capacity;
  if (h->count < h->capacity) h->count++;
  taskEXIT_CRITICAL(&lock);
}

bool monitor_history(bool long_term, size_t index, memory_sample* out) {
  history* h = long_term ? &month : &hour;
  taskENTER_CRITICAL(&lock);
  bool found = index < h->count;
  if (found) *out = h->samples[(h->next + h->capacity - h->count + index) % h->capacity];
  taskEXIT_CRITICAL(&lock);
  return found;
}

static void monitor(void* unused) {
  (void)unused;
  TickType_t woke = xTaskGetTickCount();
  uint32_t last = UINT32_MAX;
  for (;;) {
    uint32_t now = uptime();
    if (deadline && now >= deadline) {
      write_run_record(now, STOP_WATCHDOG);
      printf("\notos: the program's watchdog ran out\n");
      abort();
    }
    if (now != last) {
      if (run_record.stop == STOP_NONE) write_run_record(now, STOP_NONE);
      if (now % HOUR_INTERVAL == 0) {
        memory_sample sample;
        monitor_sample(&sample);
        remember(&hour, &sample);
        if (now % MONTH_INTERVAL == 0) remember(&month, &sample);
      }
      if (now == QUICK || (now && now % SAVE_INTERVAL == 0)) {
        saved.uptime = now;
        save();
      }
      last = now;
    }
    /* More often than once a second, so that no second is skipped. */
    vTaskDelayUntil(&woke, pdMS_TO_TICKS(500));
  }
}

void monitor_start(const ot_state* rt) {
  watched = rt;
  hour = (history){calloc(HOUR_SAMPLES, sizeof(memory_sample)), HOUR_SAMPLES, 0, 0};
  month = (history){calloc(MONTH_SAMPLES, sizeof(memory_sample)), MONTH_SAMPLES, 0, 0};
  if (!hour.samples || !month.samples) puts("otos: no memory for the memory history");
  if (xTaskCreatePinnedToCore(monitor, "monitor", 4096, NULL, 2, NULL, 0) != pdPASS)
    puts("otos: cannot start the monitor");
}
