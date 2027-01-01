#ifndef OTOS_ESP32S3_SDL_H
#define OTOS_ESP32S3_SDL_H

/* The part of SDL 3 that native/ui and lib/ext/sdl.ot use, for a board with one
 * screen: see main/sdl.c. Values are SDL's own. */
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

typedef uint8_t Uint8;
typedef uint16_t Uint16;
typedef uint32_t Uint32;
typedef uint64_t Uint64;
typedef int64_t Sint64;

#define SDL_malloc malloc
#define SDL_calloc calloc
#define SDL_realloc realloc
#define SDL_free free
#define SDL_strdup strdup
#define SDL_strndup strndup
#define SDL_strlcpy strlcpy
#define SDL_strcasecmp strcasecmp
#define SDL_snprintf snprintf
#define SDL_max(a, b) ((a) > (b) ? (a) : (b))
#define SDL_clamp(x, a, b) ((x) < (a) ? (a) : (x) > (b) ? (b) : (x))

static inline int SDL_isalnum(int c) {
  return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

Uint32 SDL_StepUTF8(const char** text, size_t* length);
/* Always returns false. */
bool SDL_SetError(const char* format, ...) __attribute__((format(printf, 1, 2)));
const char* SDL_GetError(void);
#define SDL_OutOfMemory() SDL_SetError("Out of memory")

typedef struct {
  float r, g, b, a;
} SDL_FColor;

typedef struct SDL_Window SDL_Window;

typedef enum {
  SDL_PIXELFORMAT_RGB565 = 0x15151002,
  SDL_PIXELFORMAT_XRGB8888 = 0x16161804,
  SDL_PIXELFORMAT_ARGB8888 = 0x16362004,
  SDL_PIXELFORMAT_RGBA32 = 0x16762004,
  SDL_PIXELFORMAT_BGRA32 = 0x16362004
} SDL_PixelFormat;

typedef struct SDL_Surface {
  Uint32 flags;
  SDL_PixelFormat format;
  int w, h, pitch;
  void* pixels;
} SDL_Surface;

SDL_Surface* SDL_GetWindowSurface(SDL_Window* window);
bool SDL_UpdateWindowSurface(SDL_Window* window);
SDL_Surface* SDL_CreateSurfaceFrom(int width, int height, SDL_PixelFormat format, void* pixels,
                                   int pitch);
bool SDL_SavePNG(SDL_Surface* surface, const char* path);
bool SDL_SaveBMP(SDL_Surface* surface, const char* path);

typedef enum {
  SDL_EVENT_QUIT = 0x100,
  SDL_EVENT_WINDOW_SHOWN = 0x202,
  SDL_EVENT_WINDOW_EXPOSED = 0x204,
  SDL_EVENT_WINDOW_RESIZED = 0x206,
  SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED = 0x207,
  SDL_EVENT_WINDOW_RESTORED = 0x20B,
  SDL_EVENT_WINDOW_MOUSE_LEAVE = 0x20D,
  SDL_EVENT_WINDOW_FOCUS_GAINED = 0x20E,
  SDL_EVENT_WINDOW_FOCUS_LOST = 0x20F,
  SDL_EVENT_WINDOW_CLOSE_REQUESTED = 0x210,
  SDL_EVENT_KEY_DOWN = 0x300,
  SDL_EVENT_KEY_UP = 0x301,
  SDL_EVENT_TEXT_INPUT = 0x303,
  SDL_EVENT_MOUSE_MOTION = 0x400,
  SDL_EVENT_MOUSE_BUTTON_DOWN = 0x401,
  SDL_EVENT_MOUSE_BUTTON_UP = 0x402,
  SDL_EVENT_MOUSE_WHEEL = 0x403
} SDL_EventType;

enum { SDL_KMOD_SHIFT = 0x3, SDL_KMOD_CTRL = 0xc0, SDL_KMOD_ALT = 0x300, SDL_KMOD_GUI = 0xc00 };

enum { SDL_BUTTON_LEFT = 1 };

enum { SDL_MOUSEWHEEL_NORMAL, SDL_MOUSEWHEEL_FLIPPED };

typedef union SDL_Event {
  Uint32 type;

  struct {
    Uint32 type, windowID;
    int data1, data2;
  } window;

  struct {
    Uint32 type, windowID, scancode, key;
    Uint16 mod;
    bool repeat;
  } key;

  struct {
    Uint32 type, windowID;
    const char* text;
  } text;

  struct {
    Uint32 type, windowID;
    float x, y;
  } motion;

  struct {
    Uint32 type, windowID;
    Uint8 button;
    float x, y;
  } button;

  struct {
    Uint32 type, windowID;
    float x, y;
    int direction;
    float mouse_x, mouse_y;
  } wheel;
} SDL_Event;

bool SDL_PollEvent(SDL_Event* event);
bool SDL_WaitEventTimeout(SDL_Event* event, int ms);
SDL_Window* SDL_GetWindowFromEvent(const SDL_Event* event);
Uint32 SDL_GetWindowID(SDL_Window* window);
bool SDL_GetWindowSize(SDL_Window* window, int* width, int* height);
float SDL_GetWindowPixelDensity(SDL_Window* window);
const char* SDL_GetKeyName(Uint32 key);
bool SDL_StartTextInput(SDL_Window* window);
bool SDL_StopTextInput(SDL_Window* window);
char* SDL_GetClipboardText(void);
bool SDL_SetClipboardText(const char* text);
void SDL_DestroySurface(SDL_Surface* surface);

#endif
