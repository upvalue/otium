#include "../../native/ui/text.h"
#include <hb-ot.h>
#include <hb.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Noreturn static void fail(const char* message) {
  fprintf(stderr, "%s: %s\n", message, SDL_GetError());
  exit(1);
}

static void check(bool ok, const char* message) {
  if (!ok) fail(message);
}

static float width_of(const char* string, int face, float size, float scale) {
  OtuiText* text = otui_text_get(string, face, size, -1, scale);
  check(text != NULL, string);
  return otui_text_size(text, 0);
}

static float pen_of(const OtuiGlyph* g) { return g->x + (float)g->phase / OTUI_PHASES; }

// Compare placement with the font's own, unrounded advances and kerning.
static void check_spacing(float size, float scale) {
  const char* string = "illimitable minimum wavily";
  hb_blob_t* blob = hb_blob_create_from_file(otui_font_builtin(0));
  hb_face_t* face = hb_face_create(blob, 0);
  hb_font_t* font = hb_font_create(face);
  hb_buffer_t* buffer = hb_buffer_create();
  hb_buffer_add_utf8(buffer, string, -1, 0, -1);
  hb_buffer_guess_segment_properties(buffer);
  hb_shape(font, buffer, NULL, 0);
  unsigned count;
  hb_glyph_position_t* ideal = hb_buffer_get_glyph_positions(buffer, &count);
  const OtuiGlyph* glyphs = NULL;
  OtuiText* text = otui_text_get(string, 0, size, -1, scale);
  check(text && otui_text_glyphs(text, &glyphs) == (int)count, "glyph count");
  float pen = 0, units = size * scale / hb_face_get_upem(face);
  bool between = false;
  for (unsigned i = 0; i < count; ++i) {
    float x = pen + ideal[i].x_offset * units;
    check(fabsf(pen_of(&glyphs[i]) - x) <= 0.5f / OTUI_PHASES + 0.01f,
          "glyphs sit within half a phase of their ideal position");
    if (glyphs[i].phase) between = true;
    pen += ideal[i].x_advance * units;
  }
  check(between, "glyphs use positions between pixels");
  check(fabsf(otui_text_size(text, 0) - pen) <= 1, "width matches the ideal");
  hb_buffer_destroy(buffer);
  hb_font_destroy(font);
  hb_face_destroy(face);
  hb_blob_destroy(blob);
}

static long ink_of(int face, float scale, int phase, OtuiBitmap* bitmap) {
  const OtuiGlyph* glyphs = NULL;
  OtuiText* text = otui_text_get("l", face, 20, -1, scale);
  check(text && otui_text_glyphs(text, &glyphs) == 1, "single glyph");
  check(otui_glyph_render(glyphs[0].font, glyphs[0].index, phase, bitmap), "render");
  long ink = 0;
  for (int i = 0; i < bitmap->w * bitmap->h; ++i) ink += bitmap->pixels[i];
  return ink;
}

static void check_rendering(float scale) {
  OtuiBitmap still, moved;
  long ink = ink_of(0, scale, 0, &still), shifted = ink_of(0, scale, 2, &moved);
  check(labs(ink - shifted) < ink / 50, "a phase moves ink without adding any");
  check(still.w != moved.w || memcmp(still.pixels, moved.pixels, (size_t)still.w * still.h) != 0,
        "phases draw differently");
  SDL_free(still.pixels);
  SDL_free(moved.pixels);
  int heavy = otui_font_variant(0, 700, 0, 0);
  check(heavy >= 2 && heavy == otui_font_variant(0, 700, 0, 0), "variants are deduplicated");
  check(ink_of(heavy, scale, 0, &still) > ink * 5 / 4, "weight thickens strokes");
  SDL_free(still.pixels);
}

static void check_wrapping(float scale) {
  const char* string = "one two  three four-five éé日本語";
  float natural = width_of(string, 0, 16, scale);
  OtuiText* text = otui_text_get(string, 0, 16, natural / scale, scale);
  float line = otui_text_size(text, 1);
  check(otui_text_size(text, 0) == natural, "text fits its own width");
  for (float width = 0; width < natural / scale; width += 3) {
    text = otui_text_get(string, 0, 16, width, scale);
    check(text != NULL, "wrapped text");
    check(width < 30 || otui_text_size(text, 0) <= floorf(width * scale), "lines fit the width");
    check(otui_text_size(text, 1) > line, "narrow text takes more lines");
    const OtuiGlyph* glyphs;
    int count = otui_text_glyphs(text, &glyphs);
    for (int i = 1; i < count; ++i) check(glyphs[i].y >= glyphs[i - 1].y, "lines run downwards");
  }
  float one = otui_text_size(otui_text_get("a", 0, 16, -1, scale), 1);
  float two = otui_text_size(otui_text_get("a\n", 0, 16, -1, scale), 1);
  check(two > one && two == otui_text_size(otui_text_get("a\r\nb", 0, 16, 500, scale), 1),
        "newlines add lines");
  int loose = otui_font_variant(0, 0, 2, 0);
  check(otui_text_size(otui_text_get("a\nb", loose, 16, -1, scale), 1) == 64 * scale,
        "line height is a multiple of the size");
  int tight = otui_font_variant(0, 0, 1, 0);
  check(otui_text_size(otui_text_get("a", tight, 16, -1, scale), 1) == one &&
            otui_text_size(otui_text_get("a\nb", tight, 16, -1, scale), 1) == one + 16 * scale,
        "tight lines keep room for descenders");
  int spaced = otui_font_variant(0, 0, 0, 0.5f);
  check(fabsf(width_of("abcd", spaced, 16, scale) - width_of("abcd", 0, 16, scale) - 32 * scale) <=
            1,
        "letter spacing is in ems");
}

static void check_carets(float scale) {
  float positions[32];
  const OtuiGlyph* glyphs = NULL;
  OtuiText* text = otui_text_get("AV", 0, 32, -1, scale);
  check(otui_text_carets(text, positions, 3), "kerning carets");
  otui_text_glyphs(text, &glyphs);
  check(fabsf(positions[1] - pen_of(&glyphs[1])) <= 1, "caret follows shaped V origin");
  float shaped = positions[1];
  text = otui_text_get("A", 0, 32, -1, scale);
  check(otui_text_carets(text, positions, 2), "standalone A");
  check(shaped < positions[1], "kerning differs from prefix measurement");

  text = otui_text_get("office", 0, 32, -1, scale);
  check(otui_text_carets(text, positions, 7), "ligature carets");
  check(otui_text_glyphs(text, &glyphs) == 4, "font shapes ffi as a ligature");
  check(fabsf(positions[1] - pen_of(&glyphs[1])) <= 1 && positions[2] > positions[1] &&
            positions[3] > positions[2] && positions[3] < positions[4],
        "interior ligature carets stay in shaped cluster");

  text = otui_text_get("éλA", 0, 32, -1, scale);
  check(otui_text_carets(text, positions, 4), "UTF-8 codepoint carets");
  otui_text_glyphs(text, &glyphs);
  check(fabsf(positions[2] - pen_of(&glyphs[2])) <= 1, "byte offsets become codepoint indices");
  check(!otui_text_carets(text, positions, 3), "undersized buffer rejected");
  // Spaces must keep their advances even at the end of an unwrapped line.
  const char* spaced[] = {"   ", "a  ", " a b ", "é  λ "};
  for (int sample = 0; sample < 4; ++sample) {
    text = otui_text_get(spaced[sample], 1, 18, -1, scale);
    int count = (int)SDL_utf8strlen(spaced[sample]);
    check(otui_text_carets(text, positions, count + 1), "whitespace carets");
    for (int j = 1; j <= count; ++j)
      check(positions[j] > positions[j - 1], "spaces advance the caret");
    check(fabsf(positions[count] - otui_text_size(text, 0)) <= 1, "trailing caret includes spaces");
  }
  text = otui_text_get("אבג", 0, 32, -1, scale);
  check(otui_text_carets(text, positions, 4), "right-to-left carets");
  check(positions[0] > positions[1] && positions[2] > positions[3] && positions[3] == 0,
        "right-to-left carets run backwards");
  text = otui_text_get("", 0, 32, -1, scale);
  check(otui_text_carets(text, positions, 1) && positions[0] == 0, "empty caret");
  check(otui_text_get("bad \xff\xe2\x82 bytes\t.", 0, 16, 40, scale) != NULL, "malformed UTF-8");
}

int main(void) {
  for (int scale = 1; scale <= 2; ++scale) {
    check_spacing(13, scale);
    check_rendering(scale);
    check_wrapping(scale);
    check_carets(scale);
  }
  otui_text_clear();
  puts("UI text checks passed");
  return 0;
}
