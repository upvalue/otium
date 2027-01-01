#ifndef OTOS_CRASH_H
#define OTOS_CRASH_H

#include "otium.h"

/* The runtime whose calls to note down if the board crashes. */
void crash_watch(const ot_state* rt);

/* After a crash, shows what happened and waits for a choice: start again, which
 * it does by itself after a while, or start in safe mode. Uses nothing of
 * Otium's, which hasn't started yet. */
void crash_screen(void);

/* Prints where Otium was, then forgets it. */
void crash_report(void);

#endif
