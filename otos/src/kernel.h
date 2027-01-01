#ifndef OTOS_KERNEL_H
#define OTOS_KERNEL_H

#include "otium.h"

#include <stddef.h>
#include <stdint.h>

/* What a board file supplies: mps2.c for QEMU, esp32s3/main/board.c for the
 * Waveshare board. The board's reset code sets
 * up the console and clock and then calls kmain. */
[[noreturn]] void kmain(void);

void console_write(const char* bytes, size_t length);
/* Waits for a byte. Returns -1 instead if ^C interrupts Otium code. */
int console_read_byte(void);

/* Set by ^C while console_evaluating is true; the runtime's interrupt flag. */
extern volatile sig_atomic_t console_interrupt;
extern volatile bool console_evaluating;

/* Nanoseconds since boot. */
uint64_t kernel_uptime_ns(void);

/* The most bytes of objects the heap may hold. */
extern const size_t board_heap_limit;
/* What ^D does, for the greeting: "shuts down" or "restarts". */
extern const char board_stop_verb[];
/* Called once the runtime is ready, before the REPL: defines the board's
 * procedures and runs its startup program. Returns false when the program
 * asked to exit, with its status. */
bool board_start(ot_state* rt, int* status);
/* Called before a planned reset, while the runtime still works. */
void board_stop(ot_state* rt);

/* Evaluates a file as the REPL would a form: ^C interrupts it, and an error
 * is printed. Returns false when it asked to exit, with its status. */
bool kernel_run_file(ot_state* rt, const char* path, int* status);

/* Resets the board. Under QEMU with -no-reboot this ends the emulator. */
[[noreturn]] void board_reset(bool failure);

/* The console on handles 0, 1 and 2 and the embedded files, read-only. */
extern const ot_io_host kernel_io_host;

#endif
