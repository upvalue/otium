/* A sampling profiler for Otium's CPU. The other CPU reads which instruction
 * it is at from a debug register, which doesn't slow it down. */
#include "board.h"

#include "esp_timer.h"
#include "soc/assist_debug_reg.h"
#include "soc/soc.h"

#include <stdio.h>
#include <stdlib.h>

#define INTERVAL 200 /* microseconds */
#define SAMPLES 20000
#define LINE 20

static uint32_t* samples;
static volatile size_t taken;
static esp_timer_handle_t timer;

static void sample(void* unused) {
  (void)unused;
  if (taken < SAMPLES) samples[taken++] = REG_READ(ASSIST_DEBUG_CORE_1_RCD_PDEBUGPC_REG);
}

const char* profile_start(void) {
  const esp_timer_create_args_t config = {
      .callback = sample, .name = "profile", .skip_unhandled_events = true};
  if (!samples && !(samples = malloc(SAMPLES * sizeof *samples))) return "out of memory";
  if (!timer && esp_timer_create(&config, &timer) != ESP_OK) return "cannot create the timer";
  esp_timer_stop(timer);
  taken = 0;
  REG_WRITE(ASSIST_DEBUG_CORE_1_RCD_PDEBUGENABLE_REG, 1);
  REG_WRITE(ASSIST_DEBUG_CORE_1_RCD_RECORDING_REG, 1);
  return esp_timer_start_periodic(timer, INTERVAL) == ESP_OK ? NULL : "cannot start the timer";
}

static int compare(const void* a, const void* b) {
  uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
  return (x > y) - (x < y);
}

char* profile_stop(size_t* length) {
  if (!samples) return NULL;
  esp_timer_stop(timer);
  size_t count = taken, used = 0;
  char* text = malloc(count * LINE + 1);
  if (!text) return NULL;
  qsort(samples, count, sizeof *samples, compare);
  for (size_t i = 0, next; i < count; i = next) {
    for (next = i; next < count && samples[next] == samples[i];) next++;
    used += (size_t)snprintf(text + used, LINE, "%08lx %u\n", (unsigned long)samples[i],
                             (unsigned)(next - i));
  }
  free(samples);
  samples = NULL;
  *length = used;
  return text;
}
