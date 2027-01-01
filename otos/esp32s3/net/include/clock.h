#ifndef OTOS_ESP32S3_CLOCK_H
#define OTOS_ESP32S3_CLOCK_H

#include <stdbool.h>

/* Sets the clock from the network, now and every hour. Later calls do nothing.
 * The board has no battery, so losing power loses the time. */
void clock_start(void);
bool clock_is_set(void);

#endif
