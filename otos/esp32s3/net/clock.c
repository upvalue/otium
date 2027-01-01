#include "clock.h"

#include "esp_netif_sntp.h"

#include <stdio.h>
#include <time.h>

void clock_start(void) {
  static bool started;
  if (started) return;
  esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
  config.wait_for_sync = false;
  esp_err_t error = esp_netif_sntp_init(&config);
  if (error == ESP_OK) started = true;
  else printf("otos: cannot set the clock: %s\n", esp_err_to_name(error));
}

/* It starts at 1970. */
bool clock_is_set(void) { return time(NULL) > 1767225600; /* 2026 */ }
