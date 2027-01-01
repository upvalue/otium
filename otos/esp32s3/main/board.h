#ifndef OTOS_ESP32S3_BOARD_H
#define OTOS_ESP32S3_BOARD_H

#include "otium.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* monitor.c: uptime, why the board last restarted, and memory over time. */

/* Why the last run ended, kept in memory that survives everything but losing
 * power. */
typedef enum { STOP_NONE, STOP_PLANNED, STOP_FAILURE, STOP_WATCHDOG, STOP_ESCAPE } stop_kind;

typedef struct {
  const char* reason; /* why the board restarted, such as "crash" */
  bool crashed;       /* whether that was unplanned */
  uint32_t boots;     /* since flash was erased */
  uint32_t failures;  /* crashes in a row, each soon after starting */
  /* Seconds the last run lasted: exact after a restart, and up to ten
   * minutes short after losing power. */
  uint32_t previous_uptime;
  bool safe_mode; /* too many failures: don't run the startup program */
} boot_info;

extern boot_info this_boot;

/* Memory at one moment. The system's has internal RAM and PSRAM; Otium's heap
 * is set aside from PSRAM at boot. */
typedef struct {
  uint32_t uptime;
  uint32_t internal_free, internal_largest, internal_lowest;
  uint32_t psram_free, psram_largest, psram_lowest;
  uint32_t heap_used, heap_capacity, heap_swept, heap_live_lines;
  uint32_t collections;
} memory_sample;

/* Reads and updates the boot record. Call before monitor_start. */
void monitor_boot(void);
/* Counts uptime from now. Call once, when Otium starts. */
void monitor_run(void);
/* Starts sampling, with the runtime whose heap to watch. */
void monitor_start(const ot_state* rt);
void monitor_sample(memory_sample* out);
/* The index-th oldest sample, from the last hour's or the last month's.
 * False past the end. */
bool monitor_history(bool month, size_t index, memory_sample* out);
/* Restart the board unless this is called again within seconds; 0 stops. */
void monitor_watchdog(uint32_t seconds);
/* Records why the board is about to stop. */
void monitor_stopping(stop_kind stop);

/* sdl.c: holding three fingers on the screen asks for the home screen. Whoever
 * shows it says so with escape_done. If nobody does for a few seconds, the
 * board restarts, whatever Otium is doing. */
bool escape_wanted(void);
void escape_done(void);

/* natives.c */
bool define_board_natives(ot_state* rt);

/* Samples what Otium's CPU is doing, for up to four seconds. */
const char* profile_start(void);
/* A line for each address seen, with its count. The caller frees it. NULL if
 * the profiler wasn't started or there is no memory. */
char* profile_stop(size_t* length);

#endif
