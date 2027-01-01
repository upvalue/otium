/* The SDL functions that Otium's UI uses, for the board's one screen. There is
 * a single window, it fills the screen, and a finger is the mouse. Dragging up
 * or down turns the wheel, so lists scroll. */
#include "board.h"
#include "screen.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "esp_system.h"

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
/* The touch task adds events and Otium takes them, on different CPUs. */
static portMUX_TYPE queue_lock = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t arrived;

static void push(SDL_Event event) {
  taskENTER_CRITICAL(&queue_lock);
  SDL_Event* last = queue_length ? &queue[(queue_start + queue_length - 1) % QUEUED] : NULL;
  /* Movement adds up while a frame is being drawn, so it can't fill the queue
   * and push out a tap. */
  if (last && last->type == event.type && event.type == SDL_EVENT_MOUSE_WHEEL)
    last->wheel.y += event.wheel.y;
  else if (last && last->type == event.type && event.type == SDL_EVENT_MOUSE_MOTION) *last = event;
  else if (queue_length < QUEUED) queue[(queue_start + queue_length++) % QUEUED] = event;
  taskEXIT_CRITICAL(&queue_lock);
  if (arrived) xSemaphoreGive(arrived);
}

/* --- The window -------------------------------------------------------------- */

static void read_touch(void);

/* On the system's CPU, so that a tap isn't missed while Otium is busy. */
static void touch_task(void* unused) {
  (void)unused;
  for (;;) {
    if (video) read_touch();
    /* The sensor takes a reading about every 10 ms. */
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

bool SDL_Init(Uint32 flags) {
  (void)flags;
  const char* error = screen_start();
  if (error) return SDL_SetError("%s", error);
  if (!arrived && !(arrived = xSemaphoreCreateBinary())) return SDL_OutOfMemory();
  static bool reading;
  if (!reading && xTaskCreatePinnedToCore(touch_task, "touch", 4096, NULL, 4, NULL, 0) != pdPASS)
    return SDL_OutOfMemory();
  reading = true;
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
  taskENTER_CRITICAL(&queue_lock);
  queue_length = 0;
  taskEXIT_CRITICAL(&queue_lock);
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
 * step of the wheel, which scrolls by this much in otium.ui. */
#define DRAG 12
#define WHEEL_STEP 36.0f

static bool down, dragging;
/* How fast a dragging finger moves, in pixels a millisecond. Once it lets go
 * the list goes on, slowing down. */
static float speed;
static bool coasting;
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

static void push_wheel(float pixels) {
  push((SDL_Event){.wheel = {.type = SDL_EVENT_MOUSE_WHEEL,
                             .windowID = WINDOW_ID,
                             .y = pixels / WHEEL_STEP,
                             .mouse_x = (float)down_x,
                             .mouse_y = (float)down_y}});
}

/* Three fingers, held for this long, get out of an app. An app that is stuck
 * has this long to make way for the home screen. Both in milliseconds. */
#define ESCAPE_FINGERS 3
#define ESCAPE_HOLD 1500
#define ESCAPE_PATIENCE 3000

static volatile bool escaping;

bool escape_wanted(void) { return escaping; }

void escape_done(void) { escaping = false; }

/* Whether the fingers on the screen are for getting out. Once there have been
 * enough of them, nothing counts as a touch until they have all gone. */
static bool read_escape(bool touched, TickType_t now) {
  static TickType_t since, asked;
  static bool gathered, holding, used;
  if (escaping && now - asked > pdMS_TO_TICKS(ESCAPE_PATIENCE)) {
    monitor_stopping(STOP_ESCAPE);
    screen_stop();
    esp_restart();
  }
  if (!touched) gathered = holding = used = false;
  else if (screen_fingers() < ESCAPE_FINGERS) holding = false;
  else if (!gathered || !holding) {
    gathered = holding = true;
    since = now;
  } else if (!used && now - since > pdMS_TO_TICKS(ESCAPE_HOLD)) {
    asked = now;
    used = escaping = true;
  }
  return gathered;
}

static void read_touch(void) {
  static TickType_t read;
  TickType_t now = xTaskGetTickCount();
  float ms = (float)pdTICKS_TO_MS(now - read);
  read = now;
  if (ms <= 0) ms = 1;
  int x, y;
  bool touched = screen_touch(&x, &y);
  if (read_escape(touched, now)) {
    if (down && !dragging) start_dragging();
    down = dragging = true;
    coasting = false;
    speed = 0;
    return;
  }
  if (touched && !down) {
    down = true;
    /* Touching a moving list stops it, and presses nothing. */
    dragging = coasting;
    coasting = false;
    speed = 0;
    down_x = last_x = x;
    down_y = last_y = y;
    if (!dragging) {
      push_motion(x, y);
      push_button(SDL_EVENT_MOUSE_BUTTON_DOWN, x, y);
    }
  } else if (touched) {
    if (!dragging && abs(y - down_y) > DRAG && abs(y - down_y) > abs(x - down_x)) start_dragging();
    if (dragging) {
      speed += ((float)(y - last_y) / ms - speed) * fminf(ms / 40, 1);
      if (y != last_y) push_wheel((float)(y - last_y));
    } else if (x != last_x || y != last_y) push_motion(x, y);
    last_x = x;
    last_y = y;
  } else if (down) {
    down = false;
    if (dragging) coasting = fabsf(speed) > 0.15f;
    else push_button(SDL_EVENT_MOUSE_BUTTON_UP, last_x, last_y);
    /* No finger hovers over anything. */
    push((SDL_Event){.window = {.type = SDL_EVENT_WINDOW_MOUSE_LEAVE, .windowID = WINDOW_ID}});
  } else if (coasting) {
    push_wheel(speed * ms);
    speed *= expf(-ms / 325);
    coasting = fabsf(speed) > 0.03f;
  }
}

void SDL_PumpEvents(void) {}

bool SDL_PollEvent(SDL_Event* event) {
  taskENTER_CRITICAL(&queue_lock);
  bool any = queue_length > 0;
  if (any && event) {
    *event = queue[queue_start];
    queue_start = (queue_start + 1) % QUEUED;
    queue_length--;
  }
  taskEXIT_CRITICAL(&queue_lock);
  return any;
}

bool SDL_WaitEventTimeout(SDL_Event* event, int ms) {
  TickType_t start = xTaskGetTickCount();
  while (!SDL_PollEvent(event)) {
    TickType_t waited = xTaskGetTickCount() - start;
    if (ms >= 0 && waited >= pdMS_TO_TICKS(ms)) return false;
    xSemaphoreTake(arrived, ms < 0 ? portMAX_DELAY : pdMS_TO_TICKS(ms) - waited);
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
