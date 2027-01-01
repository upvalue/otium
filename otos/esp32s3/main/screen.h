#ifndef OTOS_ESP32S3_SCREEN_H
#define OTOS_ESP32S3_SCREEN_H

#include <stdbool.h>
#include <stdint.h>

/* screen.c: the 800x480 panel, its backlight, and the touch sensor. */

#define SCREEN_WIDTH 800
#define SCREEN_HEIGHT 480

/* Starts the panel and the touch sensor, with the backlight off. Later calls
 * do nothing. Returns NULL, or what went wrong. */
const char* screen_start(void);
/* The buffer to draw the next frame in, as RGB565 rows. It holds the frame
 * before the one on screen. Waits until the panel is done with it. */
uint16_t* screen_back_buffer(void);
/* Shows the back buffer from the next refresh. */
void screen_present(void);
bool screen_backlight(bool on);
/* Where the first finger is. False when nothing touches the screen. */
bool screen_touch(int* x, int* y);
/* How many fingers the last screen_touch found. */
int screen_fingers(void);

/* Turns the screen off for good, before a restart: a restart hangs while the
 * panel is being sent its picture. */
void screen_stop(void);

#endif
