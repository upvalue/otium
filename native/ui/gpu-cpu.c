// A backend that draws on the CPU, into the window's surface. For screens with
// no GPU behind them, and for captures without one. The maths follows
// shaders/rect.frag.
//
// The frame is drawn in bands of rows. A band whose instances are the same as
// when its buffer was last drawn is skipped, so a small change costs little.
#include <SDL3/SDL.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "renderer.h"

#ifndef BAND
#define BAND 16
#endif
// Where the band being drawn is kept. It is read and written for every pixel.
#ifndef BAND_MALLOC
#define BAND_MALLOC malloc
#endif
// A screen that flips between two buffers needs what each of them holds.
#define BUFFERS 2

// The pixels an instance can touch, clipped to the frame.
typedef struct {
  int x0, y0, x1, y1;
  Uint32 hash;  // Of the whole instance.
} Box;

typedef struct {
  const void* pixels;
  Uint32* bands;  // A hash of what each band shows; 0 is unknown.
} Buffer;

struct Gpu {
  SDL_Window* window;
  bool offscreen;
  Uint32 width, height, capacity;
  Box* boxes;
  Uint32* band;    // BAND rows being drawn, as 0xRRGGBB.
  Uint32* target;  // The offscreen frame.
  Buffer buffers[BUFFERS];
  int next_buffer;
  Uint8 text_coverage[256];
  int text_lightness;  // What text_coverage is for, or -1.
};

static void cpu_free(Gpu* g) {
  if (!g) return;
  for (int i = 0; i < BUFFERS; ++i) free(g->buffers[i].bands);
  free(g->target);
  free(g->band);
  free(g->boxes);
  free(g);
}

static Gpu* cpu_new(SDL_Window* window, const char* driver, bool offscreen) {
  (void)driver;
  Gpu* g = calloc(1, sizeof *g);
  if (!g) {
    SDL_OutOfMemory();
    return NULL;
  }
  g->window = window;
  g->offscreen = offscreen;
  g->text_lightness = -1;
  return g;
}

static const char* cpu_driver(Gpu* g) {
  (void)g;
  return "cpu";
}

static bool cpu_resize(Gpu* g, Uint32 width, Uint32 height) {
  if (width > 16384 || height > 16384) return SDL_SetError("UI frame is too large for the CPU");
  size_t bands = (height + BAND - 1) / BAND;
  Uint32* band = BAND_MALLOC((size_t)width * BAND * sizeof *band);
  Uint32* target = g->offscreen ? malloc((size_t)width * height * sizeof *target) : NULL;
  Uint32* hashes[BUFFERS];
  bool ok = band && (target || !g->offscreen);
  for (int i = 0; i < BUFFERS; ++i) ok = (hashes[i] = calloc(bands, sizeof(Uint32))) && ok;
  if (!ok) {
    free(band);
    free(target);
    for (int i = 0; i < BUFFERS; ++i) free(hashes[i]);
    return SDL_OutOfMemory();
  }
  free(g->band);
  free(g->target);
  g->band = band;
  g->target = target;
  for (int i = 0; i < BUFFERS; ++i) {
    free(g->buffers[i].bands);
    g->buffers[i] = (Buffer){NULL, hashes[i]};
  }
  g->width = width;
  g->height = height;
  return true;
}

static bool cpu_reserve(Gpu* g, Uint32 capacity) {
  Box* boxes = realloc(g->boxes, capacity * sizeof *boxes);
  if (!boxes) return SDL_OutOfMemory();
  g->boxes = boxes;
  g->capacity = capacity;
  return true;
}

static long long cpu_memory(Gpu* g, int kind) {
  switch (kind) {
    case 1: return (long long)g->capacity * sizeof(Box) + (long long)g->width * BAND * 4;
    case 3: return g->target ? (long long)g->width * g->height * 4 : 0;
    default: return 0;
  }
}

static int clamp(float v, int limit) { return v <= 0 ? 0 : v >= limit ? limit : (int)v; }

// The first pixel whose centre is at or past a logical coordinate.
static int pixel_from(float v, float scale, int limit) {
  return clamp(ceilf(v * scale - 0.5f), limit);
}

static Uint32 hash_words(Uint32 hash, const void* data, size_t size) {
  const Uint32* words = data;
  for (size_t i = 0; i < size / 4; ++i) hash = (hash ^ words[i]) * 16777619u;
  return hash;
}

static Box instance_box(const Rect* r, float sx, float sy, int width, int height) {
  // Coverage reaches half a pixel past an edge.
  float margin = r->shape[3] > 0 ? 0 : 0.5f;
  float mx = margin / sx, my = margin / sy;
  return (Box){pixel_from(fmaxf(r->rect[0] - mx, r->clip[0]), sx, width),
               pixel_from(fmaxf(r->rect[1] - my, r->clip[1]), sy, height),
               pixel_from(fminf(r->rect[0] + r->rect[2] + mx, r->clip[2]), sx, width),
               pixel_from(fminf(r->rect[1] + r->rect[3] + my, r->clip[3]), sy, height),
               hash_words(2166136261u, r, sizeof *r)};
}

static Uint32 to_byte(float v) { return v <= 0 ? 0 : v >= 1 ? 255 : (Uint32)(v * 255 + 0.5f); }

// Move a pixel towards color by alpha, from 0 to 256.
static inline Uint32 blend(Uint32 pixel, Uint32 color, Uint32 alpha) {
  Uint32 keep = 256 - alpha;
  Uint32 rb = ((pixel & 0xff00ff) * keep + (color & 0xff00ff) * alpha + 0x800080) >> 8;
  Uint32 g = ((pixel & 0x00ff00) * keep + (color & 0x00ff00) * alpha + 0x008000) >> 8;
  return (rb & 0xff00ff) | (g & 0x00ff00);
}

static inline Uint32 to_256(Uint32 byte) { return byte + (byte >> 7); }

static void fill_span(Uint32* p, int count, Uint32 color, Uint32 alpha) {
  if (alpha >= 256) {
    while (count-- > 0) *p++ = color;
  } else if (alpha) {
    for (; count-- > 0; ++p) *p = blend(*p, color, alpha);
  }
}

// How much of the pixel at local is inside the rectangle, as the shader has it.
static float coverage(float lx, float ly, float hx, float hy, float radius, float pixel) {
  float qx = fabsf(lx - hx) - hx + radius, qy = fabsf(ly - hy) - hy + radius;
  float distance, slope = 1;
  if (qx > 0 && qy > 0) {
    float length = sqrtf(qx * qx + qy * qy);
    distance = length - radius;
    slope = (qx + qy) / length;
  } else {
    distance = fmaxf(qx, qy) - radius;
  }
  float aa = fmaxf(slope * pixel, 0.001f);
  float t = distance / aa + 0.5f;
  if (t <= 0) return 1;
  if (t >= 1) return 0;
  return 1 - t * t * (3 - 2 * t);
}

static void draw_rect(Gpu* g, const Rect* r, const Box* b, int top, int y0, int y1, float sx,
                      float sy, Uint32 color, float alpha) {
  float hx = r->shape[0] / 2, hy = r->shape[1] / 2;
  float radius = fminf(r->shape[2], fminf(hx, hy)), pixel = 1 / sx;
  // Columns from solid0 to solid1 are clear of the corners and both sides.
  float inset = fmaxf(radius, pixel);
  int solid0 = pixel_from(r->rect[0] + inset, sx, (int)g->width);
  int solid1 = pixel_from(r->rect[0] + r->rect[2] - inset, sx, (int)g->width);
  if (solid0 < b->x0) solid0 = b->x0;
  if (solid1 > b->x1) solid1 = b->x1;
  if (solid1 < solid0) solid0 = solid1 = b->x1;
  // Between the corners only the sides themselves are partly covered.
  int side0 = pixel_from(r->rect[0] + pixel, sx, (int)g->width);
  int side1 = pixel_from(r->rect[0] + r->rect[2] - pixel, sx, (int)g->width);
  if (side0 < b->x0) side0 = b->x0;
  if (side1 > b->x1) side1 = b->x1;
  int corner0 = solid0, corner1 = solid1;
  for (int y = y0; y < y1; ++y) {
    Uint32* row = g->band + (size_t)(y - top) * g->width;
    float ly = (y + 0.5f) / sy - r->rect[1];
    bool inner = ly >= inset && ly <= r->rect[3] - inset;
    bool straight = inner && side1 > side0;
    solid0 = straight ? side0 : corner0;
    solid1 = straight ? side1 : corner1;
    for (int x = b->x0; x < b->x1; ++x) {
      if (x == solid0 && solid1 > solid0) {
        float c = inner ? 1 : coverage(hx, ly, hx, hy, radius, pixel);
        fill_span(row + x, solid1 - solid0, color, to_256(to_byte(alpha * c)));
        x = solid1 - 1;
        continue;
      }
      float c = coverage((x + 0.5f) / sx - r->rect[0], ly, hx, hy, radius, pixel);
      if (c > 0) row[x] = blend(row[x], color, to_256(to_byte(alpha * c)));
    }
  }
}

// The shader raises the coverage of light text; see text_coverage in rect.metal.
static const Uint8* text_coverage(Gpu* g, const float* color) {
  float lightness = 0.2126f * color[0] + 0.7152f * color[1] + 0.0722f * color[2];
  int key = (int)to_byte(lightness);
  if (key != g->text_lightness) {
    float power = 1 - 0.31f * lightness;
    for (int i = 0; i < 256; ++i) g->text_coverage[i] = (Uint8)to_byte(powf(i / 255.0f, power));
    g->text_lightness = key;
  }
  return g->text_coverage;
}

// Masks are placed on whole pixels at their own size, so each pixel has one
// texel.
static void draw_mask(Gpu* g, const Rect* r, const Box* b, int top, int y0, int y1, float sx,
                      float sy, const Uint8* atlas, Uint32 color, Uint32 alpha) {
  const Uint8* table = r->shape[3] > 1.5f ? text_coverage(g, r->color) : NULL;
  int u = (int)lroundf(r->uv[0] * ATLAS_SIZE) - (int)lroundf(r->rect[0] * sx);
  int v = (int)lroundf(r->uv[1] * ATLAS_SIZE) - (int)lroundf(r->rect[1] * sy);
  for (int y = y0; y < y1; ++y) {
    Uint32* row = g->band + (size_t)(y - top) * g->width;
    const Uint8* mask = atlas + (ptrdiff_t)(y + v) * ATLAS_SIZE + u;
    for (int x = b->x0; x < b->x1; ++x) {
      Uint32 c = mask[x];
      if (!c) continue;
      if (table) c = table[c];
      c = to_256(c) * alpha >> 8;
      row[x] = c >= 256 ? color : blend(row[x], color, c);
    }
  }
}

// Draw one band, unless its buffer already shows it. Returns whether it drew.
static bool draw_band(Gpu* g, const GpuFrame* f, int top, int bottom, Uint32* shown) {
  Uint32 clear = to_byte(f->clear.r) << 16 | to_byte(f->clear.g) << 8 | to_byte(f->clear.b);
  if (shown) {
    Uint32 hash = hash_words(2166136261u ^ clear, &f->atlas_generation, 4);
    for (Uint32 i = 0; i < f->count; ++i)
      if (g->boxes[i].y0 < bottom && g->boxes[i].y1 > top)
        hash = (hash ^ g->boxes[i].hash) * 16777619u;
    if (!hash) hash = 1;
    if (*shown == hash) return false;
    *shown = hash;
  }
  fill_span(g->band, (int)g->width * (bottom - top), clear, 256);
  float sx = g->width / f->logical_width, sy = g->height / f->logical_height;
  for (Uint32 i = 0; i < f->count; ++i) {
    const Rect* r = &f->rects[i];
    const Box* b = &g->boxes[i];
    int y0 = b->y0 > top ? b->y0 : top, y1 = b->y1 < bottom ? b->y1 : bottom;
    if (y0 >= y1 || b->x0 >= b->x1) continue;
    Uint32 color = to_byte(r->color[0]) << 16 | to_byte(r->color[1]) << 8 | to_byte(r->color[2]);
    if (r->shape[3] > 0)
      draw_mask(g, r, b, top, y0, y1, sx, sy, f->atlas, color, to_256(to_byte(r->color[3])));
    else draw_rect(g, r, b, top, y0, y1, sx, sy, color, r->color[3]);
  }
  return true;
}

static void store_565(Uint16* to, const Uint32* from, int count) {
  while (count-- > 0) {
    Uint32 c = *from++;
    *to++ = (Uint16)((c >> 8 & 0xf800) | (c >> 5 & 0x07e0) | (c >> 3 & 0x001f));
  }
}

// Bands hold 0xRRGGBB, which is an XRGB8888 pixel too.
static void store_band(Gpu* g, SDL_Surface* surface, int top, int bottom) {
  for (int y = top; y < bottom; ++y) {
    const Uint32* from = g->band + (size_t)(y - top) * g->width;
    Uint8* to = (Uint8*)surface->pixels + (ptrdiff_t)y * surface->pitch;
    if (surface->format == SDL_PIXELFORMAT_RGB565) store_565((Uint16*)to, from, (int)g->width);
    else
      for (Uint32 x = 0; x < g->width; ++x) ((Uint32*)to)[x] = from[x] | 0xff000000;
  }
}

static Uint32* shown_bands(Gpu* g, const void* pixels) {
  for (int i = 0; i < BUFFERS; ++i)
    if (g->buffers[i].pixels == pixels) return g->buffers[i].bands;
  Buffer* b = &g->buffers[g->next_buffer++ % BUFFERS];
  b->pixels = pixels;
  memset(b->bands, 0, (g->height + BAND - 1) / BAND * sizeof(Uint32));
  return b->bands;
}

static bool present(Gpu* g, const GpuFrame* f) {
  SDL_Surface* surface = SDL_GetWindowSurface(g->window);
  if (!surface) return false;
  // The window can change size before its event arrives; that frame is skipped.
  if (surface->w != (int)g->width || surface->h != (int)g->height) return true;
  if (surface->format != SDL_PIXELFORMAT_RGB565 && surface->format != SDL_PIXELFORMAT_XRGB8888 &&
      surface->format != SDL_PIXELFORMAT_ARGB8888)
    return SDL_SetError("The CPU can't draw in this window's pixel format");
  Uint32* shown = shown_bands(g, surface->pixels);
  bool drew = false;
  for (int top = 0, i = 0; top < surface->h; top += BAND, ++i) {
    int bottom = top + BAND < surface->h ? top + BAND : surface->h;
    if (!draw_band(g, f, top, bottom, &shown[i])) continue;
    store_band(g, surface, top, bottom);
    drew = true;
  }
  return !drew || SDL_UpdateWindowSurface(g->window);
}

static bool capture_frame(Gpu* g, const GpuFrame* f, const char* path) {
  Uint32* pixels = g->target ? g->target : malloc((size_t)g->width * g->height * 4);
  if (!pixels) return SDL_OutOfMemory();
  for (int top = 0; top < (int)g->height; top += BAND) {
    int bottom = top + BAND < (int)g->height ? top + BAND : (int)g->height;
    draw_band(g, f, top, bottom, NULL);
    Uint32* to = pixels + (size_t)top * g->width;
    for (size_t i = 0; i < (size_t)g->width * (bottom - top); ++i) to[i] = g->band[i] | 0xff000000;
  }
  // 0xAARRGGBB is BGRA in memory.
  bool ok = !path[0] || otui_save_pixels(path, pixels, (int)g->width, (int)g->height, true);
  if (pixels != g->target) free(pixels);
  return ok;
}

static bool cpu_frame(Gpu* g, const GpuFrame* f, const char* capture, bool* submitted) {
  float sx = g->width / f->logical_width, sy = g->height / f->logical_height;
  for (Uint32 i = 0; i < f->count; ++i)
    g->boxes[i] = instance_box(&f->rects[i], sx, sy, (int)g->width, (int)g->height);
  *submitted = true;
  if ((capture[0] || g->offscreen) && !capture_frame(g, f, capture)) return false;
  return g->offscreen || present(g, f);
}

const GpuBackend gpu_cpu = {cpu_new,     cpu_free,  cpu_driver, cpu_resize,
                            cpu_reserve, cpu_frame, cpu_memory};
