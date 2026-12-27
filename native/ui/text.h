#pragma once
#include <SDL3/SDL.h>

/* Main-thread text: HarfBuzz shapes, FreeType rasterizes, and line breaking
 * and placement are done here. Returned text is borrowed from the bounded
 * cache and may be evicted by a later get or invalidated by clear. Consume it
 * before another get; never free it in the caller. NULL/false report errors
 * through SDL_GetError. clear destroys runs before fonts and permits reuse.
 * size/width are logical pixels; scale converts them to physical pixels. */

/* Hinting modes. The default is light below 2x, where snapping stems to
 * pixel rows keeps small text crisp, and none from 2x up. Normal and mono
 * also place glyphs on whole pixels; the rest use quarter pixels. */
enum {
  OTUI_HINT_NORMAL,
  OTUI_HINT_LIGHT,
  OTUI_HINT_MONO,
  OTUI_HINT_NONE,
  OTUI_HINT_LIGHT_SUBPIXEL
};

enum { OTUI_BOLD = 1, OTUI_ITALIC = 2 };

/* Horizontal glyph positions per physical pixel. */
#define OTUI_PHASES 4

/* A face at one size. */
typedef struct OtuiFont OtuiFont;

/* A placed glyph: its pen position on the baseline, in whole physical pixels
 * from the top left of the text, and how many quarter pixels right of that. */
typedef struct {
  OtuiFont* font;
  Uint32 index;
  int x, y, phase;
} OtuiGlyph;

typedef struct OtuiText OtuiText;

/* A glyph's coverage, w by h bytes to free with SDL_free, and where its top
 * left lies from the pen: left to the right and top above the baseline. */
typedef struct {
  Uint8* pixels;
  int w, h, left, top;
} OtuiBitmap;

/* Register a font file (first face of a collection). Returns a face ID >= 2,
 * or -1 on error. Paths are copied and deduplicated; IDs last until clear.
 * At most 128 faces and 256 face/size pairs can be retained. */
int otui_font_register(const char* path);
/* Register face index of a file, with OTUI_BOLD/ITALIC to synthesize,
 * OTUI_HINT_* or -1 for the default, and up to 8 earlier face IDs to take
 * missing glyphs from. Identical registrations share an ID. */
int otui_font_face(const char* path, int index, int style, int hinting, const int* fallbacks,
                   int fallback_count);
/* A face ID for face with other typography: weight from 1 to 1000 (on the
 * font's weight axis, or synthesized from 600 where it has none), line height
 * as a multiple of the size, and letter spacing in ems. Weight or line height
 * 0 keeps the font's own. Text is never shorter than one line of its font. */
int otui_font_variant(int face, float weight, float line_height, float spacing);
/* The file behind built-in face 0 (UI) or 1 (mono), or NULL. */
const char* otui_font_builtin(int face);
/* Copy the family and style names of face index of a file. Returns the number
 * of faces in the file, or -1. */
int otui_font_describe(const char* path, int index, char* family, int family_cap, char* style,
                       int style_cap);
/* Physical-pixel advance of M, height, ascent and descent. */
bool otui_font_metrics(int face, float size, float scale, float* out);

/* Rasterize a glyph. Glyphs without ink succeed with a zero w and h. */
bool otui_glyph_render(OtuiFont* font, Uint32 index, int phase, OtuiBitmap* out);

/* Shape one terminal cell's grapheme. Returns the glyph count and points
 * glyphs at them, or -1. They are borrowed until the next call. */
int otui_text_cell(const char* bytes, int len, int face, float size, float scale,
                   const OtuiGlyph** glyphs);
/* Shape string, wrapping at width unless it is negative. */
OtuiText* otui_text_get(const char* string, int face, float size, float width, float scale);
int otui_text_glyphs(const OtuiText* text, const OtuiGlyph** glyphs);
/* Width (field 0) or height, in whole physical pixels. */
float otui_text_size(OtuiText* text, int field);
/* Copies whole physical-pixel caret positions into caller-owned storage.
 * Requires a single line and capacity >= codepoint count + 1. */
bool otui_text_carets(OtuiText* text, float* positions, int capacity);
void otui_text_clear(void);
