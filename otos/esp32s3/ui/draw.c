#include "draw.h"
#include "files.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include <string.h>

#define WIDTH 800
#define HEIGHT 480

static FT_Library library;
static FT_Face face;

bool draw_start(void) {
  if (FT_Init_FreeType(&library)) return false;
  for (size_t i = 0; i < embedded_file_count; i++)
    if (!strcmp(embedded_files[i].path, "/native/ui/fonts/JetBrainsMono.ttf") &&
        !FT_New_Memory_Face(library, embedded_files[i].data, (FT_Long)embedded_files[i].length, 0,
                            &face))
      return true;
  FT_Done_FreeType(library);
  return false;
}

void draw_stop(void) { FT_Done_FreeType(library); }

void draw_fill(uint16_t* pixels, int x, int y, int width, int height, uint16_t color) {
  for (int row = y; row < y + height; row++)
    for (int column = x; column < x + width; column++) pixels[row * WIDTH + column] = color;
}

static int mix(int under, int over, int alpha) { return under + (over - under) * alpha / 255; }

static uint16_t blend(uint16_t under, uint16_t over, int alpha) {
  return (uint16_t)(mix(under >> 11, over >> 11, alpha) << 11 |
                    mix(under >> 5 & 63, over >> 5 & 63, alpha) << 5 |
                    mix(under & 31, over & 31, alpha));
}

void draw_text(uint16_t* pixels, int x, int y, int size, uint16_t color, const char* text) {
  if (FT_Set_Pixel_Sizes(face, 0, (FT_UInt)size)) return;
  for (; *text; text++) {
    if (FT_Load_Char(face, (unsigned char)*text, FT_LOAD_RENDER)) continue;
    const FT_GlyphSlot glyph = face->glyph;
    for (int row = 0; row < (int)glyph->bitmap.rows; row++)
      for (int column = 0; column < (int)glyph->bitmap.width; column++) {
        int px = x + glyph->bitmap_left + column, py = y - glyph->bitmap_top + row;
        if (px < 0 || px >= WIDTH || py < 0 || py >= HEIGHT) continue;
        uint16_t* pixel = &pixels[py * WIDTH + px];
        *pixel = blend(*pixel, color, glyph->bitmap.buffer[row * glyph->bitmap.pitch + column]);
      }
    x += (int)(glyph->advance.x >> 6);
  }
}
