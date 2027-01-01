/* The board's screen: an 800x480 RGB panel refreshed from PSRAM, and a GT911
 * touch sensor. Pins and timing are from Waveshare's ESP-IDF demo. The
 * backlight and the resets hang off a CH422G I/O expander on the I2C bus. */
#include "screen.h"

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <string.h>

/* The CH422G answers on an address per register. */
#define EXPANDER_MODE 0x24
#define EXPANDER_OUTPUT 0x38
#define OUTPUTS_ENABLED 0x01

enum { TOUCH_RESET = 1 << 1, BACKLIGHT = 1 << 2, PANEL_RESET = 1 << 3, SD_DESELECT = 1 << 4 };

#define TOUCH_INTERRUPT GPIO_NUM_4
#define TOUCH_STATUS 0x814E
#define TOUCH_POINT 0x8150

static esp_lcd_panel_handle_t panel;
static i2c_master_dev_handle_t expander_mode, expander_output, touch;
static uint16_t* buffers[2];
static int back = 1;
static SemaphoreHandle_t refreshed;
static uint8_t outputs = TOUCH_RESET | PANEL_RESET | SD_DESELECT;
static bool started, leaving, touched, panel_ok;
static int touch_x, touch_y, fingers;

static IRAM_ATTR bool on_refreshed(esp_lcd_panel_handle_t unused,
                                   const esp_lcd_rgb_panel_event_data_t* event, void* data) {
  (void)unused, (void)event, (void)data;
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR(refreshed, &woken);
  return woken == pdTRUE;
}

static bool set_outputs(uint8_t value) {
  outputs = value;
  return i2c_master_transmit(expander_output, &value, 1, 100) == ESP_OK;
}

static bool start_bus(void) {
  /* Once, so that starting the screen can be tried again. */
  static bool ready;
  if (ready) return true;
  i2c_master_bus_handle_t bus;
  i2c_master_bus_config_t config = {.i2c_port = I2C_NUM_0,
                                    .sda_io_num = GPIO_NUM_8,
                                    .scl_io_num = GPIO_NUM_9,
                                    .clk_source = I2C_CLK_SRC_DEFAULT,
                                    .glitch_ignore_cnt = 7,
                                    .flags.enable_internal_pullup = true};
  i2c_device_config_t device = {.dev_addr_length = I2C_ADDR_BIT_LEN_7, .scl_speed_hz = 400000};
  if (i2c_new_master_bus(&config, &bus) != ESP_OK) return false;
  device.device_address = EXPANDER_MODE;
  if (i2c_master_bus_add_device(bus, &device, &expander_mode) != ESP_OK) return false;
  device.device_address = EXPANDER_OUTPUT;
  if (i2c_master_bus_add_device(bus, &device, &expander_output) != ESP_OK) return false;
  device.device_address = 0x5D;
  return ready = i2c_master_bus_add_device(bus, &device, &touch) == ESP_OK;
}

/* Holding the interrupt line low through the reset gives the sensor address
 * 0x5D. */
static bool reset_touch(void) {
  gpio_set_direction(TOUCH_INTERRUPT, GPIO_MODE_OUTPUT);
  gpio_set_level(TOUCH_INTERRUPT, 0);
  bool ok = set_outputs(outputs & ~TOUCH_RESET);
  vTaskDelay(pdMS_TO_TICKS(100));
  ok = ok && set_outputs(outputs | TOUCH_RESET);
  vTaskDelay(pdMS_TO_TICKS(200));
  gpio_reset_pin(TOUCH_INTERRUPT);
  return ok;
}

static bool start_panel(void) {
  esp_lcd_rgb_panel_config_t config = {
      .clk_src = LCD_CLK_SRC_DEFAULT,
      .timings = {.pclk_hz = 16000000,
                  .h_res = SCREEN_WIDTH,
                  .v_res = SCREEN_HEIGHT,
                  .hsync_pulse_width = 4,
                  .hsync_back_porch = 8,
                  .hsync_front_porch = 8,
                  .vsync_pulse_width = 4,
                  .vsync_back_porch = 8,
                  .vsync_front_porch = 8,
                  .flags.pclk_active_neg = true},
      .data_width = 16,
      .bits_per_pixel = 16,
      .num_fbs = 2,
      /* Two of these are in internal memory, so that the picture doesn't
       * shift when something else is using PSRAM. */
      .bounce_buffer_size_px = SCREEN_WIDTH * 10,
      .dma_burst_size = 64,
      .hsync_gpio_num = 46,
      .vsync_gpio_num = 3,
      .de_gpio_num = 5,
      .pclk_gpio_num = 7,
      .disp_gpio_num = -1,
      /* Blue, green, then red, each from its lowest bit. */
      .data_gpio_nums = {14, 38, 18, 17, 10, 39, 0, 45, 48, 47, 21, 1, 2, 42, 41, 40},
      .flags.fb_in_psram = true};
  esp_lcd_rgb_panel_event_callbacks_t callbacks = {.on_frame_buf_complete = on_refreshed};
  refreshed = xSemaphoreCreateBinary();
  return refreshed && esp_lcd_new_rgb_panel(&config, &panel) == ESP_OK &&
         esp_lcd_rgb_panel_register_event_callbacks(panel, &callbacks, NULL) == ESP_OK &&
         esp_lcd_panel_init(panel) == ESP_OK &&
         esp_lcd_rgb_panel_get_frame_buffer(panel, 2, (void**)&buffers[0], (void**)&buffers[1]) ==
             ESP_OK;
}

/* Interrupts run on the CPU that asked for them. The panel's copies every
 * picture out of PSRAM, which takes a good part of a CPU, so it mustn't be
 * Otium's. */
static void start_panel_task(void* caller) {
  panel_ok = start_panel();
  xTaskNotifyGive((TaskHandle_t)caller);
  vTaskDelete(NULL);
}

static bool start_panel_on_system_cpu(void) {
  if (xTaskCreatePinnedToCore(start_panel_task, "panel", 4096, xTaskGetCurrentTaskHandle(), 5, NULL,
                              0) != pdPASS)
    return false;
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  return panel_ok;
}

const char* screen_start(void) {
  if (started) return NULL;
  if (!start_bus()) return "cannot start the I2C bus";
  uint8_t mode = OUTPUTS_ENABLED;
  if (i2c_master_transmit(expander_mode, &mode, 1, 100) != ESP_OK)
    return "the I/O expander doesn't answer";
  if (!reset_touch()) return "cannot reset the touch sensor";
  if (!start_panel_on_system_cpu()) return "cannot start the panel";
  started = true;
  return NULL;
}

uint16_t* screen_back_buffer(void) {
  /* The panel leaves this buffer at the end of a refresh. */
  if (leaving) xSemaphoreTake(refreshed, pdMS_TO_TICKS(100));
  leaving = false;
  return buffers[back];
}

void screen_present(void) {
  /* One of the driver's own buffers isn't copied, only switched to. */
  esp_lcd_panel_draw_bitmap(panel, 0, 0, SCREEN_WIDTH, SCREEN_HEIGHT, buffers[back]);
  back = !back;
  xSemaphoreTake(refreshed, 0);
  leaving = true;
}

bool screen_backlight(bool on) {
  return set_outputs(on ? outputs | BACKLIGHT : outputs & ~BACKLIGHT);
}

bool screen_touch(int* x, int* y) {
  uint8_t status_register[2] = {TOUCH_STATUS >> 8, TOUCH_STATUS & 0xff}, status;
  if (started && i2c_master_transmit_receive(touch, status_register, 2, &status, 1, 20) == ESP_OK &&
      status & 0x80) {
    /* The sensor has a new reading, which it keeps until it is acknowledged. */
    uint8_t point_register[2] = {TOUCH_POINT >> 8, TOUCH_POINT & 0xff}, point[4];
    fingers = status & 0x0f;
    bool pressed = fingers > 0;
    /* A failed read says nothing about the finger, so it changes nothing. */
    if (!pressed) touched = false;
    else if (i2c_master_transmit_receive(touch, point_register, 2, point, 4, 20) == ESP_OK) {
      touched = true;
      touch_x = point[0] | point[1] << 8;
      touch_y = point[2] | point[3] << 8;
    }
    uint8_t acknowledge[3] = {TOUCH_STATUS >> 8, TOUCH_STATUS & 0xff, 0};
    i2c_master_transmit(touch, acknowledge, 3, 20);
  }
  *x = touch_x;
  *y = touch_y;
  return touched;
}

int screen_fingers(void) { return fingers; }

void screen_stop(void) {
  if (!started) return;
  screen_backlight(false);
  esp_lcd_panel_del(panel);
  started = false;
}
