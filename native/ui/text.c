#include "text.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#include FT_OUTLINE_H
#include <hb.h>
#include <hb-ot.h>
#include <limits.h>
#include <math.h>
#include <string.h>

#define MAX_FACES (128 + 2)  // With the built-in two.
#define MAX_FONTS 256
#define MAX_AXES 16
#define RUNS 128

// A registered face: a font file, the face within it, styles to synthesize,
// typography, and faces to take missing glyphs from. The ID is the index;
// 0 and 1 are the built-in faces. The file is opened on first use.
typedef struct {
  char* path;
  int index, style, hinting, fallback_count;
  int fallbacks[8];
  float weight, line_height, spacing;
  hb_blob_t* blob;
  hb_face_t* hb;
  FT_Face ft;
  int axes;
  FT_ULong axis_tags[MAX_AXES];
  FT_Fixed axis_min[MAX_AXES], axis_max[MAX_AXES], axis_values[MAX_AXES];
  const OtuiFont* active;  // The font whose size and axes ft is set to.
} Face;

// Fonts stay alive while any renderer can reference their glyphs.
struct OtuiFont {
  Face* face;
  float size, optical;  // Physical and logical pixels.
  hb_font_t* hb;        // In font units; units converts to physical pixels.
  float units;
  int hinting;
  bool bold, whole_pixels;
  int ascent, descent, height, line_skip;
  FT_Fixed axes[MAX_AXES];
  OtuiFont* fallbacks[8];
  int fallback_count;
};

typedef struct {
  int start, end;  // Bytes.
  float x, width;
  bool rtl;
} Cluster;

struct OtuiText {
  char* string;
  OtuiFont* font;
  int wrap;
  OtuiGlyph* glyphs;
  Cluster* clusters;
  int count, capacity, cluster_count, cluster_capacity, lines;
  float width, height;
};

static Face faces[MAX_FACES];
static OtuiFont fonts[MAX_FONTS];
// Shaped runs have a bounded direct-mapped cache; atlas entries don't
// reference them.
static OtuiText* runs[RUNS];
static int face_count, font_count;
static FT_Library library;
static hb_buffer_t* buffer;

static void clear_cells(void);

int otui_text_resources(void) {
  int count = font_count + (face_count > 2 ? face_count - 2 : 0);
  for (int i = 0; i < RUNS; ++i)
    if (runs[i]) ++count;
  return count;
}

const char* otui_text_error(void) { return SDL_GetError(); }

static bool ft_ok(FT_Error error, const char* doing, const char* path) {
  if (!error) return true;
  const char* reason = FT_Error_String(error);
  return SDL_SetError("%s %s: %s", doing, path, reason ? reason : "FreeType error");
}

const char* otui_font_builtin(int face) {
  return face == 1   ? OTUI_FONT_DIR "/JetBrainsMono.ttf"
         : face == 0 ? OTUI_FONT_DIR "/NotoSans.ttf"
                     : NULL;
}

static bool init_text(void) {
  if (library) return true;
  if (!ft_ok(FT_Init_FreeType(&library), "Cannot start", "FreeType")) {
    library = NULL;
    return false;
  }
  buffer = hb_buffer_create();
  for (face_count = 0; face_count < 2; ++face_count)
    faces[face_count] = (Face){.path = SDL_strdup(otui_font_builtin(face_count)), .hinting = -1};
  return true;
}

static void close_face(Face* f) {
  if (f->ft) FT_Done_Face(f->ft);
  hb_face_destroy(f->hb);
  hb_blob_destroy(f->blob);
  f->ft = NULL;
  f->hb = NULL;
  f->blob = NULL;
}

// Open the file behind a face, once. HarfBuzz and FreeType share its bytes.
static bool open_face(Face* f) {
  if (f->ft) return true;
  f->blob = hb_blob_create_from_file_or_fail(f->path);
  if (!f->blob) return SDL_SetError("Cannot read font %s", f->path);
  unsigned length;
  const char* data = hb_blob_get_data(f->blob, &length);
  if (!ft_ok(FT_New_Memory_Face(library, (const FT_Byte*)data, length, f->index, &f->ft),
             "Cannot open font", f->path)) {
    f->ft = NULL;
    close_face(f);
    return false;
  }
  if (!FT_IS_SCALABLE(f->ft)) {
    close_face(f);
    return SDL_SetError("Font has no outlines: %s", f->path);
  }
  f->hb = hb_face_create(f->blob, (unsigned)f->index & 0xffff);
  FT_MM_Var* var;
  f->axes = 0;
  if (FT_HAS_MULTIPLE_MASTERS(f->ft) && !FT_Get_MM_Var(f->ft, &var)) {
    if (var->num_axis <= MAX_AXES &&
        !FT_Get_Var_Design_Coordinates(f->ft, var->num_axis, f->axis_values)) {
      f->axes = (int)var->num_axis;
      for (int i = 0; i < f->axes; ++i) {
        f->axis_tags[i] = var->axis[i].tag;
        f->axis_min[i] = var->axis[i].minimum;
        f->axis_max[i] = var->axis[i].maximum;
      }
    }
    FT_Done_MM_Var(library, var);
  }
  f->active = NULL;
  return true;
}

static bool same_face(const Face* a, const Face* b) {
  return a->index == b->index && a->style == b->style && a->hinting == b->hinting &&
         a->weight == b->weight && a->line_height == b->line_height && a->spacing == b->spacing &&
         a->fallback_count == b->fallback_count && strcmp(a->path, b->path) == 0 &&
         memcmp(a->fallbacks, b->fallbacks, (size_t)a->fallback_count * sizeof(int)) == 0;
}

// The ID of a face like wanted, whose path is borrowed. Failed loads consume
// no registry slots.
static int add_face(Face wanted) {
  for (int i = wanted.weight || wanted.line_height || wanted.spacing ? 0 : 2; i < face_count; ++i)
    if (same_face(&faces[i], &wanted)) return i;
  if (face_count == MAX_FACES) {
    SDL_SetError("UI font face limit reached (%d)", MAX_FACES - 2);
    return -1;
  }
  if (!open_face(&wanted)) return -1;
  wanted.path = SDL_strdup(wanted.path);
  if (!wanted.path) {
    close_face(&wanted);
    return -1;
  }
  faces[face_count] = wanted;
  return face_count++;
}

int otui_font_face(const char* path, int index, int style, int hinting, const int* fallbacks,
                   int fallback_count) {
  if (!path || !*path) {
    SDL_SetError("Font path must not be empty");
    return -1;
  }
  if (index < 0 || (style & ~(OTUI_BOLD | OTUI_ITALIC)) || hinting < -1 ||
      hinting > OTUI_HINT_LIGHT_SUBPIXEL || fallback_count < 0 || fallback_count > 8 ||
      (fallback_count && !fallbacks)) {
    SDL_SetError("Invalid font face options");
    return -1;
  }
  if (!init_text()) return -1;
  Face wanted = {.path = (char*)path,
                 .index = index,
                 .style = style,
                 .hinting = hinting,
                 .fallback_count = fallback_count};
  // Fallbacks must already exist, so they can't form a cycle.
  for (int i = 0; i < fallback_count; ++i) {
    if (fallbacks[i] < 0 || fallbacks[i] >= face_count) {
      SDL_SetError("Unknown fallback font face");
      return -1;
    }
    wanted.fallbacks[i] = fallbacks[i];
  }
  return add_face(wanted);
}

int otui_font_register(const char* path) { return otui_font_face(path, 0, 0, -1, NULL, 0); }

int otui_font_variant(int face, float weight, float line_height, float spacing) {
  if (!init_text()) return -1;
  if (face < 0 || face >= face_count || !(weight >= 0 && weight <= 1000) ||
      !(line_height >= 0 && line_height <= 10) || !(spacing >= -1 && spacing <= 10)) {
    SDL_SetError("Invalid font typography");
    return -1;
  }
  const Face* f = &faces[face];
  Face wanted = {.path = f->path,
                 .index = f->index,
                 .style = f->style,
                 .hinting = f->hinting,
                 .fallback_count = f->fallback_count,
                 .weight = weight,
                 .line_height = line_height,
                 .spacing = spacing};
  memcpy(wanted.fallbacks, f->fallbacks, sizeof(wanted.fallbacks));
  return add_face(wanted);
}

int otui_font_describe(const char* path, int index, char* family, int family_cap, char* style,
                       int style_cap) {
  if (!path || index < 0 || !family || !style || family_cap < 1 || style_cap < 1) {
    SDL_SetError("Invalid font description request");
    return -1;
  }
  if (!init_text()) return -1;
  FT_Face ft;
  if (!ft_ok(FT_New_Face(library, path, index, &ft), "Cannot open font", path)) return -1;
  SDL_strlcpy(family, ft->family_name ? ft->family_name : "", (size_t)family_cap);
  SDL_strlcpy(style, ft->style_name ? ft->style_name : "", (size_t)style_cap);
  int count = (int)ft->num_faces;
  FT_Done_Face(ft);
  return count;
}

static void free_text(OtuiText* text) {
  if (!text) return;
  SDL_free(text->string);
  SDL_free(text->glyphs);
  SDL_free(text->clusters);
  SDL_free(text);
}

void otui_text_clear(void) {
  clear_cells();
  for (int i = 0; i < RUNS; ++i) {
    free_text(runs[i]);
    runs[i] = NULL;
  }
  for (int i = 0; i < font_count; ++i) hb_font_destroy(fonts[i].hb);
  memset(fonts, 0, sizeof(fonts));
  font_count = 0;
  for (int i = 0; i < face_count; ++i) {
    close_face(&faces[i]);
    SDL_free(faces[i].path);
  }
  memset(faces, 0, sizeof(faces));
  face_count = 0;
  if (!library) return;
  hb_buffer_destroy(buffer);
  buffer = NULL;
  FT_Done_FreeType(library);
  library = NULL;
}

// Set the face's FreeType object to font's size and axes.
static bool activate(OtuiFont* font) {
  Face* f = font->face;
  if (f->active == font) return true;
  f->active = NULL;
  if (f->axes && !ft_ok(FT_Set_Var_Design_Coordinates(f->ft, (FT_UInt)f->axes, font->axes),
                        "Cannot set the axes of", f->path))
    return false;
  if (!ft_ok(FT_Set_Char_Size(f->ft, 0, (FT_F26Dot6)lroundf(font->size * 64), 72, 72),
             "Cannot size font", f->path))
    return false;
  f->active = font;
  return true;
}

static int ceil_units(FT_Pos units, FT_Fixed scale) {
  return (int)((FT_MulFix(units, scale) + 63) >> 6);
}

static OtuiFont* face_font(int face, float size, float scale) {
  float pixels = size * scale;
  for (int i = 0; i < font_count; ++i)
    if (fonts[i].face == &faces[face] && fonts[i].size == pixels && fonts[i].optical == size)
      return &fonts[i];
  Face* f = &faces[face];
  if (!open_face(f)) return NULL;
  OtuiFont* fallbacks[8];
  for (int i = 0; i < f->fallback_count; ++i)
    if (!(fallbacks[i] = face_font(f->fallbacks[i], size, scale))) return NULL;
  if (font_count == MAX_FONTS) {
    SDL_SetError("UI font size limit reached (%d)", MAX_FONTS);
    return NULL;
  }
  OtuiFont* font = &fonts[font_count];
  *font = (OtuiFont){.face = f, .size = pixels, .optical = size};
  font->hinting = f->hinting >= 0 ? f->hinting : scale >= 2 ? OTUI_HINT_NONE : OTUI_HINT_LIGHT;
  font->whole_pixels = font->hinting == OTUI_HINT_NORMAL || font->hinting == OTUI_HINT_MONO;
  font->bold = (f->style & OTUI_BOLD) != 0;
  bool weighted = false;
  float coordinates[MAX_AXES];
  for (int i = 0; i < f->axes; ++i) {
    FT_Fixed value = f->axis_values[i];
    if (f->axis_tags[i] == FT_MAKE_TAG('o', 'p', 's', 'z')) value = lroundf(size * 65536);
    if (f->axis_tags[i] == FT_MAKE_TAG('w', 'g', 'h', 't') && f->weight) {
      value = lroundf(f->weight * 65536);
      weighted = true;
    }
    font->axes[i] = SDL_clamp(value, f->axis_min[i], f->axis_max[i]);
    coordinates[i] = font->axes[i] / 65536.0f;
  }
  if (f->weight >= 600 && !weighted) font->bold = true;
  if (!activate(font)) return NULL;
  unsigned upem = hb_face_get_upem(f->hb);
  font->hb = hb_font_create(f->hb);
  hb_font_set_scale(font->hb, (int)upem, (int)upem);
  if (f->axes) hb_font_set_var_coords_design(font->hb, coordinates, (unsigned)f->axes);
  font->units = pixels / upem;
  FT_Fixed y_scale = f->ft->size->metrics.y_scale;
  font->ascent = ceil_units(f->ft->ascender, y_scale);
  font->descent = ceil_units(f->ft->descender, y_scale);
  font->height = ceil_units(f->ft->ascender - f->ft->descender, y_scale);
  font->line_skip = ceil_units(f->ft->height, y_scale);
  if (f->line_height) font->line_skip = (int)fmaxf(1, roundf(f->line_height * pixels));
  memcpy(font->fallbacks, fallbacks, (size_t)f->fallback_count * sizeof(fallbacks[0]));
  font->fallback_count = f->fallback_count;
  ++font_count;
  return font;
}

static bool valid_face(int face, float size, float scale) {
  if (!init_text()) return false;
  if (face < 0 || face >= face_count || !isfinite(size) || size < 1 || size > 256 ||
      !isfinite(scale) || scale < 1 || scale > 4)
    return SDL_SetError("Invalid UI text options");
  return true;
}

bool otui_font_metrics(int face, float size, float scale, float* out) {
  if (!out || !valid_face(face, size, scale)) return false;
  OtuiFont* font = face_font(face, size, scale);
  if (!font) return false;
  hb_codepoint_t glyph = 0;
  hb_font_get_nominal_glyph(font->hb, 'M', &glyph);
  out[0] = roundf(hb_font_get_glyph_h_advance(font->hb, glyph) * font->units);
  out[1] = (float)font->height;
  out[2] = (float)font->ascent;
  out[3] = (float)font->descent;
  return true;
}

bool otui_glyph_render(OtuiFont* font, Uint32 index, int phase, OtuiBitmap* out) {
  *out = (OtuiBitmap){0};
  if (!activate(font)) return false;
  FT_Face ft = font->face->ft;
  FT_Int32 flags = FT_LOAD_NO_BITMAP;
  switch (font->hinting) {
    case OTUI_HINT_NORMAL: flags |= FT_LOAD_TARGET_NORMAL; break;
    case OTUI_HINT_MONO: flags |= FT_LOAD_TARGET_MONO; break;
    case OTUI_HINT_NONE: flags |= FT_LOAD_NO_HINTING; break;
    default: flags |= FT_LOAD_TARGET_LIGHT;
  }
  if (!ft_ok(FT_Load_Glyph(ft, index, flags), "Cannot load a glyph of", font->face->path))
    return false;
  FT_GlyphSlot slot = ft->glyph;
  if (slot->format != FT_GLYPH_FORMAT_OUTLINE) return true;
  if (font->bold) {
    FT_Pos strength = (FT_Pos)(font->size * 64 / 24);
    FT_Outline_Embolden(&slot->outline, strength);
    FT_Outline_Translate(&slot->outline, -strength / 2, -strength / 2);
  }
  if (font->face->style & OTUI_ITALIC) {
    FT_Matrix slant = {0x10000, 0x366A, 0, 0x10000};  // 12 degrees.
    FT_Outline_Transform(&slot->outline, &slant);
  }
  FT_Outline_Translate(&slot->outline, phase * 64 / OTUI_PHASES, 0);
  bool mono = font->hinting == OTUI_HINT_MONO;
  if (!ft_ok(FT_Render_Glyph(slot, mono ? FT_RENDER_MODE_MONO : FT_RENDER_MODE_NORMAL),
             "Cannot draw a glyph of", font->face->path))
    return false;
  const FT_Bitmap* bitmap = &slot->bitmap;
  if (!bitmap->width || !bitmap->rows) return true;
  int w = (int)bitmap->width, h = (int)bitmap->rows;
  Uint8* pixels = SDL_malloc((size_t)w * h);
  if (!pixels) return false;
  for (int y = 0; y < h; ++y) {
    const Uint8* src = bitmap->buffer + y * bitmap->pitch;
    if (mono)
      for (int x = 0; x < w; ++x) pixels[y * w + x] = src[x / 8] & (0x80 >> x % 8) ? 255 : 0;
    else memcpy(pixels + y * w, src, (size_t)w);
  }
  *out = (OtuiBitmap){pixels, w, h, slot->bitmap_left, slot->bitmap_top};
  return true;
}

// The codepoint at *at, which moves past it. Never reads beyond end.
static Uint32 next_codepoint(const char* string, int* at, int end) {
  const char* p = string + *at;
  size_t left = (size_t)(end - *at);
  Uint32 cp = SDL_StepUTF8(&p, &left);
  int next = (int)(p - string);
  *at = next > *at ? next : *at + 1;
  return cp;
}

static Uint32 previous_codepoint(const char* string, int at, int start) {
  if (at <= start) return 0;
  int from = at - 1;
  while (from > start && ((Uint8)string[from] & 0xc0) == 0x80) --from;
  return next_codepoint(string, &from, at);
}

// Whether cp belongs to the character before it: marks, joiners, selectors.
static bool joins_previous(Uint32 cp) {
  switch (hb_unicode_general_category(hb_unicode_funcs_get_default(), cp)) {
    case HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK:
    case HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK:
    case HB_UNICODE_GENERAL_CATEGORY_SPACING_MARK:
    case HB_UNICODE_GENERAL_CATEGORY_FORMAT: return true;
    default: return false;
  }
}

static OtuiFont* font_for(OtuiFont* font, Uint32 cp) {
  hb_codepoint_t glyph;
  if (cp < 0x20 || hb_font_get_nominal_glyph(font->hb, cp, &glyph)) return font;
  for (int i = 0; i < font->fallback_count; ++i)
    if (hb_font_get_nominal_glyph(font->fallbacks[i]->hb, cp, &glyph)) return font->fallbacks[i];
  return font;
}

static bool grow(void** items, int* capacity, int need, size_t size) {
  if (need <= *capacity) return true;
  int wanted = *capacity ? *capacity : 32;
  while (wanted < need) wanted *= 2;
  void* moved = SDL_realloc(*items, (size_t)wanted * size);
  if (!moved) return false;
  *items = moved;
  *capacity = wanted;
  return true;
}

// Shape bytes start to end, all in one font and script, from *pen.
static bool shape_run(OtuiText* text, OtuiFont* font, hb_script_t script, int start, int end,
                      int baseline, float* pen) {
  hb_buffer_clear_contents(buffer);
  hb_buffer_add_utf8(buffer, text->string, (int)strlen(text->string), (unsigned)start, end - start);
  if (script != HB_SCRIPT_COMMON) hb_buffer_set_script(buffer, script);
  hb_buffer_guess_segment_properties(buffer);
  float spacing = text->font->face->spacing * text->font->size;
  // Spaced letters shouldn't be joined.
  hb_feature_t separate[] = {{HB_TAG('l', 'i', 'g', 'a'), 0, 0, (unsigned)-1},
                             {HB_TAG('c', 'l', 'i', 'g'), 0, 0, (unsigned)-1}};
  hb_shape(font->hb, buffer, separate, spacing ? 2 : 0);
  if (!hb_buffer_allocation_successful(buffer)) return SDL_OutOfMemory();
  unsigned count;
  const hb_glyph_info_t* info = hb_buffer_get_glyph_infos(buffer, &count);
  const hb_glyph_position_t* position = hb_buffer_get_glyph_positions(buffer, NULL);
  bool rtl = HB_DIRECTION_IS_BACKWARD(hb_buffer_get_direction(buffer));
  if (!grow((void**)&text->glyphs, &text->capacity, text->count + (int)count, sizeof(OtuiGlyph)) ||
      !grow((void**)&text->clusters, &text->cluster_capacity, text->cluster_count + (int)count,
            sizeof(Cluster)))
    return false;
  for (unsigned i = 0; i < count;) {
    unsigned first = i, bytes = info[i].cluster;
    float left = *pen;
    bool control = (Uint8)text->string[bytes] < 0x20;
    for (; i < count && info[i].cluster == bytes; ++i) {
      if (control) continue;
      float advance = position[i].x_advance * font->units;
      float x = *pen + position[i].x_offset * font->units;
      int quarters = (int)floorf((font->whole_pixels ? roundf(x) : x) * OTUI_PHASES + 0.5f);
      int whole = (int)floorf((float)quarters / OTUI_PHASES);
      text->glyphs[text->count++] =
          (OtuiGlyph){font, info[i].codepoint, whole,
                      baseline - (int)roundf(position[i].y_offset * font->units),
                      quarters - whole * OTUI_PHASES};
      *pen += font->whole_pixels ? roundf(advance) : advance;
    }
    if (text->string[bytes] == '\t') {
      hb_codepoint_t space = 0;
      hb_font_get_nominal_glyph(font->hb, ' ', &space);
      *pen += 4 * hb_font_get_glyph_h_advance(font->hb, space) * font->units;
    }
    if (!control) *pen += spacing;
    // Clusters run backwards through right-to-left text.
    int after = rtl ? (first ? (int)info[first - 1].cluster : end)
                    : (i < count ? (int)info[i].cluster : end);
    text->clusters[text->cluster_count++] = (Cluster){(int)bytes, after, left, *pen - left, rtl};
  }
  return true;
}

// Shape a line, or as much of a paragraph as will be broken into them, and
// give its width.
static bool shape_line(OtuiText* text, int start, int end, int baseline, float* width) {
  float pen = 0;
  for (int at = start; at < end;) {
    int from = at;
    Uint32 cp = next_codepoint(text->string, &at, end);
    OtuiFont* font = font_for(text->font, cp);
    hb_unicode_funcs_t* unicode = hb_unicode_funcs_get_default();
    hb_script_t script = hb_unicode_script(unicode, cp);
    if (script == HB_SCRIPT_INHERITED) script = HB_SCRIPT_COMMON;
    while (at < end) {
      int next = at;
      Uint32 last = cp;
      cp = next_codepoint(text->string, &next, end);
      if (!joins_previous(cp) && last != 0x200d) {
        if (font_for(text->font, cp) != font) break;
        hb_script_t other = hb_unicode_script(unicode, cp);
        if (other != HB_SCRIPT_COMMON && other != HB_SCRIPT_INHERITED) {
          if (script == HB_SCRIPT_COMMON) script = other;
          else if (other != script) break;
        }
      }
      at = next;
    }
    if (!shape_run(text, font, script, from, at, baseline, &pen)) return false;
  }
  *width = pen;
  return true;
}

static bool is_space(Uint32 cp) { return cp == ' ' || cp == '\t' || cp == 0x3000; }

static bool is_hyphen(Uint32 cp) {
  return cp == '-' || (cp >= 0x2010 && cp <= 0x2014 && cp != 0x2011);
}

static bool is_ideograph(Uint32 cp) {
  return (cp >= 0x3041 && cp <= 0x30ff) || (cp >= 0x3400 && cp <= 0x9fff) ||
         (cp >= 0xf900 && cp <= 0xfaff) || (cp >= 0x20000 && cp <= 0x3ffff);
}

static bool is_word(Uint32 cp) {
  return cp >= 0x80 ? !is_hyphen(cp) && cp != 0xa0
                    : SDL_isalnum((int)cp) || cp == ')' || cp == '\'' || cp == '"';
}

// Whether a line may start at byte at: after spaces, after a hyphen inside a
// word, and next to ideographs unless closing punctuation follows.
static bool can_break(const char* string, int start, int at, int end) {
  int next = at;
  Uint32 cp = next_codepoint(string, &next, end), previous = previous_codepoint(string, at, start);
  if (is_space(cp)) return false;
  if (is_space(previous)) return true;
  if (is_hyphen(previous)) {
    int hyphen = at - 1;
    while (hyphen > start && ((Uint8)string[hyphen] & 0xc0) == 0x80) --hyphen;
    return is_word(cp) && is_word(previous_codepoint(string, hyphen, start));
  }
  if (is_ideograph(cp)) return true;
  return is_ideograph(previous) && is_word(cp) && !(cp >= 0x3001 && cp <= 0x301f) &&
         !(cp >= 0xff01 && cp <= 0xff5e);
}

// Lay out one line of the finished text, below the ones before it.
static bool add_line(OtuiText* text, int start, int end) {
  const OtuiFont* font = text->font;
  int lead = font->face->line_height ? SDL_max(0, (font->line_skip - font->height) / 2) : 0;
  float width;
  if (!shape_line(text, start, end, text->lines * font->line_skip + lead + font->ascent, &width))
    return false;
  text->width = fmaxf(text->width, width);
  ++text->lines;
  return true;
}

// Break bytes start to end into lines no wider than the text's wrap width,
// using each cluster's advance from shaping them as one line.
static bool wrap_lines(OtuiText* text, int start, int end) {
  float* advances = SDL_malloc((size_t)(end - start) * sizeof(float));
  if (!advances) return false;
  for (int i = 0; i < end - start; ++i) advances[i] = -1;  // Inside a cluster.
  for (int i = 0; i < text->cluster_count; ++i)
    advances[text->clusters[i].start - start] = text->clusters[i].width;
  text->count = text->cluster_count = 0;
  bool ok = true;
  int line = start, chance = start;
  float x = 0;
  for (int at = start; ok && at < end; ++at) {
    float advance = advances[at - start];
    if (((Uint8)text->string[at] & 0xc0) == 0x80 || advance < 0) continue;
    if (at > line && can_break(text->string, start, at, end)) chance = at;
    int next = at;
    // Spaces hang past the edge; anything else starts a line.
    while (ok && !is_space(next_codepoint(text->string, &next, end)) && at > line &&
           x + advance > text->wrap) {
      next = at;
      int stop = chance > line ? chance : at, trimmed = stop;
      while (trimmed > line && is_space((Uint8)text->string[trimmed - 1])) --trimmed;
      ok = add_line(text, line, trimmed);
      line = stop;
      x = 0;
      for (int i = line; i < at; ++i)
        if (advances[i - start] > 0) x += advances[i - start];
    }
    x += advance;
  }
  SDL_free(advances);
  return ok && add_line(text, line, end);
}

static bool lay_out(OtuiText* text) {
  const char* string = text->string;
  int length = (int)strlen(string);
  for (int start = 0;;) {
    int newline = start;
    while (newline < length && string[newline] != '\n') ++newline;
    int end = newline;
    if (end > start && newline < length && string[end - 1] == '\r') --end;
    int count = text->count, clusters = text->cluster_count;
    if (text->wrap > 0) {
      // Spaces at the end of a wrapped line take no room.
      while (end > start && is_space((Uint8)string[end - 1])) --end;
      // Measure away from the lines already placed, then keep it if it fits.
      OtuiText whole = {.string = text->string, .font = text->font, .wrap = text->wrap};
      float width;
      bool ok = shape_line(&whole, start, end, 0, &width);
      if (ok && width > text->wrap) {
        whole.lines = text->lines;
        whole.width = text->width;
        ok = wrap_lines(&whole, start, end) &&
             grow((void**)&text->glyphs, &text->capacity, count + whole.count, sizeof(OtuiGlyph)) &&
             grow((void**)&text->clusters, &text->cluster_capacity, clusters + whole.cluster_count,
                  sizeof(Cluster));
        if (ok) {
          memcpy(text->glyphs + count, whole.glyphs, (size_t)whole.count * sizeof(OtuiGlyph));
          memcpy(text->clusters + clusters, whole.clusters,
                 (size_t)whole.cluster_count * sizeof(Cluster));
          text->count += whole.count;
          text->cluster_count += whole.cluster_count;
          text->lines = whole.lines;
          text->width = whole.width;
        }
      } else if (ok) {
        ok = add_line(text, start, end);
      }
      SDL_free(whole.glyphs);
      SDL_free(whole.clusters);
      if (!ok) return false;
    } else if (!add_line(text, start, end)) {
      return false;
    }
    if (newline == length) break;
    start = newline + 1;
  }
  const OtuiFont* font = text->font;
  text->width = ceilf(text->width - 0.01f);
  // A line height set below the font's closes up lines without cutting off
  // the first one's accents or the last one's descenders.
  int last = font->face->line_height ? SDL_max(font->height, font->line_skip) : font->height;
  text->height = (float)(last + (text->lines - 1) * font->line_skip);
  return true;
}

OtuiText* otui_text_get(const char* string, int face, float size, float width, float scale) {
  if (!string || !isfinite(width) || width > 1048576 || strlen(string) > INT_MAX / 2) {
    SDL_SetError("Invalid UI text options");
    return NULL;
  }
  if (!valid_face(face, size, scale)) return NULL;
  OtuiFont* font = face_font(face, size, scale);
  if (!font) return NULL;
  // Zero means no wrapping. A zero-width Yoga constraint must still wrap, so
  // use the narrowest width for it.
  int wrap = width < 0 ? 0 : (int)fmaxf(1, floorf(width * scale));
  Uint32 hash = 2166136261u;
  for (const unsigned char* p = (const unsigned char*)string; *p; ++p)
    hash = (hash ^ *p) * 16777619u;
  unsigned slot = (hash ^ (Uint32)wrap ^ (Uint32)(font->size * 64) ^ (Uint32)face) % RUNS;
  OtuiText* cached = runs[slot];
  if (cached && cached->font == font && cached->wrap == wrap && strcmp(cached->string, string) == 0)
    return cached;
  OtuiText* text = SDL_calloc(1, sizeof(*text));
  if (!text) return NULL;
  text->font = font;
  text->wrap = wrap;
  text->string = SDL_strdup(string);
  if (!text->string || !lay_out(text)) {
    free_text(text);
    return NULL;
  }
  free_text(cached);
  runs[slot] = text;
  return text;
}

int otui_text_glyphs(const OtuiText* text, const OtuiGlyph** glyphs) {
  *glyphs = text->glyphs;
  return text->count;
}

// Terminal cells: one grapheme shaped on its own, so it lands in its column
// whatever the font's advances or ligatures. Shapes are cached by face, size
// and bytes; the table empties when it fills, as glyphs live in the atlas.
#ifndef CELL_SLOTS
#define CELL_SLOTS 8192
#endif
#define CELL_GLYPHS (CELL_SLOTS * 4)
#define CELL_BYTES 31
#define CELL_MOST 64

typedef struct {
  const OtuiFont* font;
  Uint8 len;
  char bytes[CELL_BYTES];
  Uint16 count;
  Uint32 first;
} CellEntry;

static CellEntry cells[CELL_SLOTS];
static OtuiGlyph cell_glyphs[CELL_GLYPHS];
static int cell_used, cell_glyph_count;
static OtuiGlyph scratch_glyphs[CELL_MOST];

static void clear_cells(void) {
  memset(cells, 0, sizeof(cells));
  cell_used = cell_glyph_count = 0;
}

static int shape_cell(OtuiFont* font, const char* bytes, int len, OtuiGlyph* out) {
  OtuiText text = {.font = font, .string = SDL_strndup(bytes, (size_t)len)};
  int n = -1;
  if (text.string && add_line(&text, 0, (int)strlen(text.string))) {
    n = text.count < CELL_MOST ? text.count : CELL_MOST;
    if (n) memcpy(out, text.glyphs, (size_t)n * sizeof(OtuiGlyph));
  }
  SDL_free(text.string);
  SDL_free(text.glyphs);
  SDL_free(text.clusters);
  return n;
}

int otui_text_cell(const char* bytes, int len, int face, float size, float scale,
                   const OtuiGlyph** glyphs) {
  if (!bytes || len < 1 || !glyphs || !valid_face(face, size, scale)) return -1;
  OtuiFont* font = face_font(face, size, scale);
  if (!font) return -1;
  if (len > CELL_BYTES) {
    *glyphs = scratch_glyphs;
    return shape_cell(font, bytes, len, scratch_glyphs);
  }
  Uint32 hash = 2166136261u ^ (Uint32)(font - fonts);
  for (int i = 0; i < len; ++i) hash = (hash ^ (Uint8)bytes[i]) * 16777619u;
  for (Uint32 probe = 0;; ++probe) {
    CellEntry* e = &cells[(hash + probe) % CELL_SLOTS];
    if (!e->len) break;
    if (e->font == font && e->len == len && memcmp(e->bytes, bytes, (size_t)len) == 0) {
      *glyphs = &cell_glyphs[e->first];
      return e->count;
    }
  }
  if (cell_used >= CELL_SLOTS * 3 / 4 || cell_glyph_count > CELL_GLYPHS - CELL_MOST) clear_cells();
  OtuiGlyph* out = &cell_glyphs[cell_glyph_count];
  int n = shape_cell(font, bytes, len, out);
  if (n < 0) return -1;
  Uint32 slot = hash % CELL_SLOTS;
  while (cells[slot].len) slot = (slot + 1) % CELL_SLOTS;
  CellEntry* e = &cells[slot];
  e->font = font;
  e->len = (Uint8)len;
  memcpy(e->bytes, bytes, (size_t)len);
  e->count = (Uint16)n;
  e->first = (Uint32)cell_glyph_count;
  cell_glyph_count += n;
  ++cell_used;
  *glyphs = out;
  return n;
}

float otui_text_size(OtuiText* text, int field) { return field ? text->height : text->width; }

bool otui_text_carets(OtuiText* text, float* positions, int capacity) {
  if (!text || !positions || capacity < 1 || text->lines > 1)
    return SDL_SetError("Caret positions require a single line and an output buffer");
  // Clusters are in bytes; Otium indexes strings by codepoint.
  int bytes = (int)strlen(text->string), codepoints = 0;
  int* indices = SDL_malloc(((size_t)bytes + 1) * sizeof(*indices));
  if (!indices) return false;
  for (int i = 0; i < bytes; ++i) {
    indices[i] = codepoints;
    if (((Uint8)text->string[i] & 0xc0) != 0x80) ++codepoints;
  }
  indices[bytes] = codepoints;
  bool ok = capacity > codepoints;
  if (!ok) SDL_SetError("Caret output buffer is too small");
  float end = 0;
  for (int i = 0; ok && i <= codepoints; ++i) positions[i] = 0;
  for (int i = 0; ok && i < text->cluster_count; ++i) {
    const Cluster* c = &text->clusters[i];
    int first = indices[c->start], last = indices[c->end];
    // Preserve codepoint editing inside ligatures using the shaped cluster's
    // span. This is interpolation, not font-provided ligature caret data.
    for (int j = first; j < last; ++j) {
      float fraction = (float)(j - first) / (last - first);
      positions[j] = roundf(c->x + c->width * (c->rtl ? 1 - fraction : fraction));
    }
    if (c->end == bytes) end = c->rtl ? c->x : c->x + c->width;
  }
  if (ok) positions[codepoints] = roundf(end);
  SDL_free(indices);
  return ok;
}
