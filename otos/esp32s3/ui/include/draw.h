#ifndef OTOS_DRAW_H
#define OTOS_DRAW_H

#include <stdbool.h>
#include <stdint.h>

/* Text and rectangles for screens that can't use Otium. Pixels are the whole
 * screen in RGB565. */
bool draw_start(void);
void draw_stop(void);
void draw_fill(uint16_t* pixels, int x, int y, int width, int height, uint16_t color);
/* y is the baseline. */
void draw_text(uint16_t* pixels, int x, int y, int size, uint16_t color, const char* text);

#endif
