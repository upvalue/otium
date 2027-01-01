/* Board layer for Waveshare's ESP32-S3-Touch-LCD-7, over ESP-IDF: a UART
 * console, the clock, memory for the heap, files in flash, and restarting.
 * Otium runs in a task of its own on CPU 1. */
#include "board.h"
#include "crash.h"
#include "kernel.h"
#include "screen.h"
#include "wifi.h"

#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_core_dump.h"
#include "esp_heap_caps.h"
#include "esp_partition.h"
#include "esp_littlefs.h"
#include "esp_pthread.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CONSOLE UART_NUM_0
#define OTIUM_STACK (64 * 1024)
#define STARTUP_PROGRAM "/data/main.ot"
/* This many quick crashes in a row, and nothing runs but the REPL. */
#define GIVE_UP 6
/* What runs when there is no startup program: the home screen. */
#define HOME_PROGRAM "/otos/esp32s3/lib/start.ot"

/* --- Memory ------------------------------------------------------------------ */

/* The heap's chunks come from one region taken at boot, so nothing else can
 * break up the space they need. The rest of PSRAM is for the C heap, which holds
 * compiled code, stacks and large objects, and for the screen's two
 * 768,000-byte frame buffers. */
#define CHUNK_COUNT 6
#define CHUNK_SIZE (512u * 1024u)

/* Less than the region holds, since objects never fill it completely. Large
 * objects count towards this too, though they are in the C heap. */
const size_t board_heap_limit = CHUNK_COUNT * CHUNK_SIZE / 4 * 3;

static unsigned char* chunks;
static bool chunk_used[CHUNK_COUNT];

void* ot_host_chunk_alloc(size_t size) {
  if (!chunks || size != CHUNK_SIZE) return NULL;
  for (size_t i = 0; i < CHUNK_COUNT; i++) {
    if (chunk_used[i]) continue;
    chunk_used[i] = true;
    return chunks + i * CHUNK_SIZE;
  }
  return NULL;
}

void ot_host_chunk_free(void* chunk) {
  chunk_used[((unsigned char*)chunk - chunks) / CHUNK_SIZE] = false;
}

/* --- Time -------------------------------------------------------------------- */

uint64_t kernel_uptime_ns(void) { return (uint64_t)esp_timer_get_time() * 1000u; }

void ot_host_sleep(uint64_t ns) {
  TickType_t ticks = (TickType_t)(ns / (1000000u * portTICK_PERIOD_MS));
  vTaskDelay(ticks ? ticks : 1);
}

/* Each tick costs a look at the timers and sockets. */
#define TICK 5000 /* microseconds */

bool ot_host_ticker(void (*tick)(void* data), void* data) {
  static esp_timer_handle_t timer;
  if (timer) {
    esp_timer_stop_blocking(timer, portMAX_DELAY);
    esp_timer_delete(timer);
    timer = NULL;
  }
  if (!tick) return true;
  const esp_timer_create_args_t config = {
      .callback = tick, .arg = data, .name = "ticker", .skip_unhandled_events = true};
  return esp_timer_create(&config, &timer) == ESP_OK &&
         esp_timer_start_periodic(timer, TICK) == ESP_OK;
}

/* --- Console ----------------------------------------------------------------- */

volatile sig_atomic_t console_interrupt;
volatile bool console_evaluating;

/* Bytes typed, or -1 to wake a read that ^C interrupts. */
static QueueHandle_t input;

/* While Otium code runs, ^C sets the interrupt flag and drops typeahead.
 * Otherwise it reaches the line editor like any other byte. */
static void read_console(void* unused) {
  (void)unused;
  for (;;) {
    uint8_t byte;
    if (uart_read_bytes(CONSOLE, &byte, 1, portMAX_DELAY) != 1) continue;
    int16_t item = byte;
    if (byte == 0x03 && console_evaluating) {
      console_interrupt = 1;
      xQueueReset(input);
      item = -1;
    }
    /* Wait for room, so that pasted text isn't lost. The driver holds more,
     * and looks for ^C again once there is some. */
    while (xQueueSend(input, &item, pdMS_TO_TICKS(100)) != pdTRUE) {}
  }
}

int console_read_byte(void) {
  fflush(stdout);
  for (;;) {
    int16_t item;
    xQueueReceive(input, &item, portMAX_DELAY);
    if (item >= 0) return item;
    if (console_evaluating && console_interrupt) return -1;
  }
}

void console_write(const char* bytes, size_t length) {
  /* stdout has a buffer of its own; keep the two in order. */
  fflush(stdout);
  size_t start = 0;
  for (size_t i = 0; i < length; i++) {
    if (bytes[i] != '\n') continue;
    if (i > start) uart_write_bytes(CONSOLE, bytes + start, i - start);
    uart_write_bytes(CONSOLE, "\r\n", 2);
    start = i + 1;
  }
  if (length > start) uart_write_bytes(CONSOLE, bytes + start, length - start);
}

static void console_init(void) {
  ESP_ERROR_CHECK(uart_driver_install(CONSOLE, 4096, 0, 0, NULL, 0));
  uart_vfs_dev_use_driver(CONSOLE);
  input = xQueueCreate(1024, sizeof(int16_t));
  assert(input);
  xTaskCreatePinnedToCore(read_console, "console", 3072, NULL, 5, NULL, 0);
}

/* --- Files ------------------------------------------------------------------- */

/* Paths under /data are files in flash that can be written. Every other path
 * is built into the image, and handled by kernel_io_host. */
#define DATA_HANDLES 1000

static int io_open(void* data, const char* path, unsigned flags, intptr_t* handle) {
  if (strncmp(path, "/data/", 6) != 0) return kernel_io_host.open(data, path, flags, handle);
  int mode = flags & OT_IO_WRITE ? (flags & OT_IO_READ ? O_RDWR : O_WRONLY) : O_RDONLY;
  if (flags & OT_IO_CREATE) mode |= O_CREAT;
  if (flags & OT_IO_TRUNCATE) mode |= O_TRUNC;
  if (flags & OT_IO_APPEND) mode |= O_APPEND;
  if (flags & OT_IO_EXCLUSIVE) mode |= O_EXCL;
  int fd = open(path, mode, 0666);
  if (fd < 0) return errno ? errno : EIO;
  *handle = DATA_HANDLES + fd;
  return 0;
}

static long io_read(void* data, intptr_t handle, uint8_t* bytes, size_t length) {
  if (handle < DATA_HANDLES) return kernel_io_host.read(data, handle, bytes, length);
  ssize_t count = read((int)(handle - DATA_HANDLES), bytes, length);
  return count < 0 ? -errno : (long)count;
}

static long io_write(void* data, intptr_t handle, const uint8_t* bytes, size_t length) {
  if (handle < DATA_HANDLES) return kernel_io_host.write(data, handle, bytes, length);
  ssize_t count = write((int)(handle - DATA_HANDLES), bytes, length);
  if (count == 0 && length) return -ENOSPC;
  return count < 0 ? -errno : (long)count;
}

static int io_close(void* data, intptr_t handle) {
  if (handle < DATA_HANDLES) return kernel_io_host.close(data, handle);
  return close((int)(handle - DATA_HANDLES)) ? errno : 0;
}

static const ot_io_host board_io_host = {io_open, io_read, io_write, io_close, NULL};

/* Formats the partition only when it is blank, so damaged files are left for
 * someone to look at. */
static void mount_data(void) {
  esp_vfs_littlefs_conf_t config = {.base_path = "/data", .partition_label = "data"};
  esp_err_t error = esp_vfs_littlefs_register(&config);
  if (error == ESP_OK) return;
  const esp_partition_t* partition = esp_partition_find_first(
      ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_LITTLEFS, "data");
  uint32_t words[64];
  bool blank = partition != NULL;
  for (size_t at = 0; blank && at < 16384; at += sizeof words) {
    blank = esp_partition_read(partition, at, words, sizeof words) == ESP_OK;
    for (size_t i = 0; blank && i < 64; i++) blank = words[i] == UINT32_MAX;
  }
  if (blank) {
    puts("otos: formatting /data");
    config.format_if_mount_failed = true;
    error = esp_vfs_littlefs_register(&config);
  }
  if (error != ESP_OK) printf("otos: cannot open /data: %s\n", esp_err_to_name(error));
}

/* --- Starting and stopping --------------------------------------------------- */

const char board_stop_verb[] = "restarts";

static void report_boot(void) {
  printf("otos: boot %lu, after %s; the last run took %lu s\n", (unsigned long)this_boot.boots,
         this_boot.reason, (unsigned long)this_boot.previous_uptime);
  if (!this_boot.crashed) return;
  char reason[200];
  if (esp_core_dump_image_check() == ESP_OK) {
    if (esp_core_dump_get_panic_reason(reason, sizeof reason) == ESP_OK)
      printf("otos: it crashed with: %s\n", reason);
    crash_report();
    puts("otos: read the crash dump with `just esp32s3-crash`");
  }
}

bool board_start(ot_state* rt, int* status) {
  ot_value result;
  static const char require[] = "(require board)";
  if (!ot_set_io_host(rt, &board_io_host, NULL) || !define_board_natives(rt) ||
      !ot_add_load_path(rt, "/otos/esp32s3/lib") || !ot_add_load_path(rt, "/data/app") ||
      !ot_eval(rt, require, sizeof require - 1, &result))
    printf("otos: the board module isn't available: %s\n", ot_error(rt));
  monitor_start(rt);
  crash_watch(rt);
  report_boot();
  struct stat info;
  const char* program = stat(STARTUP_PROGRAM, &info) ? HOME_PROGRAM : STARTUP_PROGRAM;
  /* The home screen has a safe mode of its own, without the app, unless the
   * board keeps crashing even so. */
  if (this_boot.safe_mode && this_boot.failures < GIVE_UP) program = HOME_PROGRAM;
  else if (this_boot.safe_mode) {
    printf("otos: safe mode: not running %s, after %lu crashes soon after starting. "
           "(board/restart!) tries it again.\n",
           program, (unsigned long)this_boot.failures);
    return true;
  }
  return kernel_run_file(rt, program, status);
}

void board_stop(ot_state* rt) {
  /* In case a hook never returns. */
  monitor_watchdog(10);
  ot_value result;
  static const char hooks[] = "(board/run-restart-hooks)";
  if (!ot_eval(rt, hooks, sizeof hooks - 1, &result))
    printf("otos: restart hooks failed: %s\n", ot_error(rt));
  if (!ot_flush_ports(rt)) printf("otos: cannot flush ports: %s\n", ot_error(rt));
}

[[noreturn]] void board_reset(bool failure) {
  puts(failure ? "otos: restarting after a failure" : "otos: restarting");
  fflush(stdout);
  esp_vfs_littlefs_unregister("data");
  monitor_stopping(failure ? STOP_FAILURE : STOP_PLANNED);
  screen_stop();
  uart_wait_tx_done(CONSOLE, pdMS_TO_TICKS(1000));
  /* So a runtime that can't start doesn't restart in a tight loop. */
  if (failure) vTaskDelay(pdMS_TO_TICKS(2000));
  esp_restart();
}

static void run_otium(void* unused) {
  (void)unused;
  /* Threads that C code starts for Otium, which are the ones that connect to
   * sites. Checking certificates takes a second or more, so it is done on the
   * system's CPU, to leave this one to the UI. sdkconfig.defaults gives them
   * the idle task's priority, so they take turns with it: if it never ran,
   * several connections in a row would look like a hang. */
  esp_pthread_cfg_t threads = esp_pthread_get_default_config();
  threads.stack_alloc_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
  threads.pin_to_core = 0;
  ESP_ERROR_CHECK(esp_pthread_set_cfg(&threads));
  crash_screen();
  monitor_run();
  kmain();
}

void app_main(void) {
  esp_err_t error = nvs_flash_init();
  if (error == ESP_ERR_NVS_NO_FREE_PAGES || error == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    error = nvs_flash_init();
  }
  ESP_ERROR_CHECK(error);
  /* Where ext.ui.native finds ui-config.ot. */
  setenv("OTIUM_BUILD", "/otos/esp32s3/ui", 1);
  setenv("OTIUM_NET_LIBRARY", "otium-net", 1);
  monitor_boot();
  console_init();
  mount_data();
  const char* problem = network_start();
  if (problem) printf("otos: no network: %s\n", problem);
  chunks = heap_caps_aligned_alloc(CHUNK_SIZE, CHUNK_COUNT * CHUNK_SIZE, MALLOC_CAP_SPIRAM);
  if (!chunks) puts("otos: no PSRAM for the heap");
  /* Internal memory, which is faster than PSRAM and works while flash is
   * being written. */
  static StackType_t stack[OTIUM_STACK];
  static StaticTask_t task;
  xTaskCreateStaticPinnedToCore(run_otium, "otium", OTIUM_STACK, NULL, 1, stack, &task, 1);
}
