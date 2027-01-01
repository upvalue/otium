/* The SDL functions that Otium's UI uses, for the board's one screen. There is
 * a single window, it fills the screen, and a finger is the mouse. Dragging up
 * or down turns the wheel, so lists scroll. */
#include "screen.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <SDL3/SDL.h>
#include <math.h>

struct SDL_Window {
  SDL_Surface surface;
};

enum { WINDOW_ID = 1, WINDOW_INPUT_FOCUS = 0x200 };

static SDL_Window window;
static bool window_open, lit, video;
static char error_text[256];
static char* clipboard;

/* --- Errors and text --------------------------------------------------------- */

bool SDL_SetError(const char* format, ...) {
  char text[sizeof error_text];
  va_list arguments;
  va_start(arguments, format);
  vsnprintf(text, sizeof text, format, arguments);
  va_end(arguments);
  strlcpy(error_text, text, sizeof error_text);
  return false;
}

const char* SDL_GetError(void) { return error_text; }

/* The next character, or U+FFFD for a byte that isn't UTF-8. 0 at the end. */
Uint32 SDL_StepUTF8(const char** text, size_t* length) {
  const Uint8* p = (const Uint8*)*text;
  size_t left = length ? *length : strnlen(*text, 4), size = 1;
  if (!left || !p[0]) return 0;
  Uint32 c = p[0], lowest = 0;
  if (c >= 0xc2 && c < 0xe0) size = 2, c &= 0x1f, lowest = 0x80;
  else if (c >= 0xe0 && c < 0xf0) size = 3, c &= 0x0f, lowest = 0x800;
  else if (c >= 0xf0 && c < 0xf5) size = 4, c &= 0x07, lowest = 0x10000;
  else if (c >= 0x80) c = 0xfffd;
  bool valid = size <= left;
  for (size_t i = 1; valid && i < size; i++) {
    valid = (p[i] & 0xc0) == 0x80;
    c = c << 6 | (p[i] & 0x3f);
  }
  if (!valid || c < lowest || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) size = 1, c = 0xfffd;
  *text += size;
  if (length) *length -= size;
  return c;
}

/* --- Events ------------------------------------------------------------------ */

#define QUEUED 32

static SDL_Event queue[QUEUED];
static unsigned queue_start, queue_length;

static void push(SDL_Event event) {
  if (queue_length == QUEUED) return;
  queue[(queue_start + queue_length++) % QUEUED] = event;
}

/* --- The window -------------------------------------------------------------- */

bool SDL_Init(Uint32 flags) {
  (void)flags;
  const char* error = screen_start();
  if (error) return SDL_SetError("%s", error);
  return video = true;
}

Uint32 SDL_WasInit(Uint32 flags) { return video ? flags : 0; }

void SDL_Quit(void) { video = false; }

void SDL_SetMainReady(void) {}

SDL_Window* SDL_CreateWindow(const char* title, int width, int height, Uint64 flags) {
  (void)title, (void)width, (void)height, (void)flags;
  if (!video) return SDL_SetError("The screen hasn't started"), NULL;
  if (window_open) return SDL_SetError("The board's screen has room for one window"), NULL;
  window.surface = (SDL_Surface){.format = SDL_PIXELFORMAT_RGB565,
                                 .w = SCREEN_WIDTH,
                                 .h = SCREEN_HEIGHT,
                                 .pitch = SCREEN_WIDTH * 2};
  window_open = true;
  /* Nothing left from a window before this one. */
  queue_length = 0;
  /* Whatever size was asked for. */
  push((SDL_Event){.window = {SDL_EVENT_WINDOW_RESIZED, WINDOW_ID, SCREEN_WIDTH, SCREEN_HEIGHT}});
  return &window;
}

void SDL_DestroyWindow(SDL_Window* w) {
  (void)w;
  window_open = false;
  lit = false;
  screen_backlight(false);
}

SDL_Surface* SDL_GetWindowSurface(SDL_Window* w) {
  w->surface.pixels = screen_back_buffer();
  return &w->surface;
}

bool SDL_UpdateWindowSurface(SDL_Window* w) {
  (void)w;
  screen_present();
  /* Only now is there something to light up. */
  if (!lit) lit = screen_backlight(true);
  return true;
}

Uint64 SDL_GetWindowFlags(SDL_Window* w) {
  (void)w;
  return WINDOW_INPUT_FOCUS;
}

static bool size(int* width, int* height) {
  if (width) *width = SCREEN_WIDTH;
  if (height) *height = SCREEN_HEIGHT;
  return true;
}

bool SDL_GetWindowSize(SDL_Window* w, int* width, int* height) {
  (void)w;
  return size(width, height);
}

bool SDL_GetWindowSizeInPixels(SDL_Window* w, int* width, int* height) {
  (void)w;
  return size(width, height);
}

bool SDL_SetWindowSize(SDL_Window* w, int width, int height) {
  (void)w, (void)width, (void)height;
  return SDL_SetError("The board's window always fills the screen");
}

float SDL_GetWindowPixelDensity(SDL_Window* w) {
  (void)w;
  return 1;
}

Uint32 SDL_GetWindowID(SDL_Window* w) {
  (void)w;
  return WINDOW_ID;
}

bool SDL_RaiseWindow(SDL_Window* w) {
  (void)w;
  return true;
}

/* --- Touch ------------------------------------------------------------------- */

/* How far a finger moves before it is dragging, and how far it drags for one
 * step of the wheel. */
#define DRAG 12
#define WHEEL_STEP 40.0f

static bool down, dragging;
static int down_x, down_y, last_x, last_y;

static void push_motion(int x, int y) {
  push((SDL_Event){.motion = {SDL_EVENT_MOUSE_MOTION, WINDOW_ID, (float)x, (float)y}});
}

static void push_button(SDL_EventType type, int x, int y) {
  push((SDL_Event){.button = {type, WINDOW_ID, SDL_BUTTON_LEFT, (float)x, (float)y}});
}

/* A drag lets go of whatever was pressed, outside it so that it isn't
 * activated. */
static void start_dragging(void) {
  dragging = true;
  push_motion(-1, -1);
  push_button(SDL_EVENT_MOUSE_BUTTON_UP, -1, -1);
}

void SDL_PumpEvents(void) {
  static TickType_t read;
  TickType_t now = xTaskGetTickCount();
  /* The sensor takes a reading about every 10 ms. */
  if (!video || now - read < pdMS_TO_TICKS(10)) return;
  read = now;
  int x, y;
  bool touched = screen_touch(&x, &y);
  if (touched && !down) {
    down = true;
    dragging = false;
    down_x = last_x = x;
    down_y = last_y = y;
    push_motion(x, y);
    push_button(SDL_EVENT_MOUSE_BUTTON_DOWN, x, y);
  } else if (touched && (x != last_x || y != last_y)) {
    if (!dragging && abs(y - down_y) > DRAG && abs(y - down_y) > abs(x - down_x)) start_dragging();
    if (dragging)
      push((SDL_Event){.wheel = {.type = SDL_EVENT_MOUSE_WHEEL,
                                 .windowID = WINDOW_ID,
                                 .y = (y - last_y) / WHEEL_STEP,
                                 .mouse_x = (float)down_x,
                                 .mouse_y = (float)down_y}});
    else push_motion(x, y);
    last_x = x;
    last_y = y;
  } else if (!touched && down) {
    down = false;
    if (!dragging) push_button(SDL_EVENT_MOUSE_BUTTON_UP, last_x, last_y);
    /* No finger hovers over anything. */
    push((SDL_Event){.window = {.type = SDL_EVENT_WINDOW_MOUSE_LEAVE, .windowID = WINDOW_ID}});
  }
}

bool SDL_PollEvent(SDL_Event* event) {
  SDL_PumpEvents();
  if (!queue_length) return false;
  if (event) {
    *event = queue[queue_start];
    queue_start = (queue_start + 1) % QUEUED;
    queue_length--;
  }
  return true;
}

bool SDL_WaitEventTimeout(SDL_Event* event, int ms) {
  TickType_t start = xTaskGetTickCount();
  while (!SDL_PollEvent(event)) {
    if (ms >= 0 && xTaskGetTickCount() - start >= pdMS_TO_TICKS(ms)) return false;
    vTaskDelay(pdMS_TO_TICKS(5));
  }
  return true;
}

void SDL_Delay(Uint32 ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

SDL_Window* SDL_GetWindowFromEvent(const SDL_Event* event) {
  (void)event;
  return window_open ? &window : NULL;
}

/* --- What the board doesn't have --------------------------------------------- */

const char* SDL_GetKeyName(Uint32 key) {
  (void)key;
  return "";
}

bool SDL_StartTextInput(SDL_Window* w) {
  (void)w;
  return true;
}

bool SDL_StopTextInput(SDL_Window* w) {
  (void)w;
  return true;
}

char* SDL_GetClipboardText(void) { return strdup(clipboard ? clipboard : ""); }

bool SDL_SetClipboardText(const char* text) {
  char* copy = strdup(text);
  if (!copy) return SDL_OutOfMemory();
  free(clipboard);
  clipboard = copy;
  return true;
}

bool SDL_SetHint(const char* name, const char* value) {
  (void)name, (void)value;
  return true;
}

bool SDL_SetAppMetadata(const char* name, const char* version, const char* id) {
  (void)name, (void)version, (void)id;
  return true;
}

Uint32 SDL_GetWindowProperties(SDL_Window* w) {
  (void)w;
  return 0;
}

void* SDL_GetPointerProperty(Uint32 properties, const char* name, void* missing) {
  (void)properties, (void)name;
  return missing;
}

Sint64 SDL_GetNumberProperty(Uint32 properties, const char* name, Sint64 missing) {
  (void)properties, (void)name;
  return missing;
}

const char* SDL_GetCurrentVideoDriver(void) { return "board"; }

static const char no_images[] = "This board can't load or save images";

SDL_Surface* SDL_LoadSurface(const char* path) {
  (void)path;
  return SDL_SetError("%s", no_images), NULL;
}

SDL_Surface* SDL_CreateSurfaceFrom(int width, int height, SDL_PixelFormat format, void* pixels,
                                   int pitch) {
  (void)width, (void)height, (void)format, (void)pixels, (void)pitch;
  return SDL_SetError("%s", no_images), NULL;
}

SDL_Surface* SDL_ScaleSurface(SDL_Surface* surface, int width, int height, int mode) {
  (void)surface, (void)width, (void)height, (void)mode;
  return SDL_SetError("%s", no_images), NULL;
}

bool SDL_SavePNG(SDL_Surface* surface, const char* path) {
  (void)surface, (void)path;
  return SDL_SetError("%s", no_images);
}

bool SDL_SaveBMP(SDL_Surface* surface, const char* path) { return SDL_SavePNG(surface, path); }

bool SDL_SetWindowIcon(SDL_Window* w, SDL_Surface* icon) {
  (void)w, (void)icon;
  return true;
}

void SDL_DestroySurface(SDL_Surface* surface) { (void)surface; }

void* SDL_Metal_CreateView(SDL_Window* w) {
  (void)w;
  return NULL;
}

void* SDL_Metal_GetLayer(void* view) {
  (void)view;
  return NULL;
}

void SDL_Metal_DestroyView(void* view) { (void)view; }
