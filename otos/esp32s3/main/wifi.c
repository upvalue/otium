/* Wi-Fi as a station. ESP-IDF keeps the network's name and password in NVS,
 * unencrypted, as it does without flash encryption. */
#include "wifi.h"

#include "esp_event.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool started, wanted;
static volatile wifi_status status;
static volatile bool scanning;
static volatile int reason;
static char address[16];
static esp_timer_handle_t retry;

static void connect_again(void* unused) {
  (void)unused;
  if (wanted) esp_wifi_connect();
}

static void on_event(void* unused, esp_event_base_t base, int32_t id, void* data) {
  (void)unused;
  if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    const ip_event_got_ip_t* event = data;
    snprintf(address, sizeof address, IPSTR, IP2STR(&event->ip_info.ip));
    reason = 0;
    status = WIFI_CONNECTED;
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
    const wifi_event_sta_disconnected_t* event = data;
    address[0] = 0;
    if (!wanted) return;
    /* Leaving one network to join another isn't a failure. */
    if (event->reason != WIFI_REASON_ASSOC_LEAVE) {
      reason = event->reason;
      status = WIFI_FAILED;
    }
    esp_timer_stop(retry);
    esp_timer_start_once(retry, 3000000);
  } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
    scanning = false;
  }
}

static const char* message(esp_err_t error) {
  return error == ESP_OK ? NULL : esp_err_to_name(error);
}

const char* network_start(void) {
  esp_err_t error = esp_netif_init();
  return message(error ? error : esp_event_loop_create_default());
}

static const char* start(void) {
  if (started) return NULL;
  static bool prepared;
  esp_err_t error;
  if (!prepared) {
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    const esp_timer_create_args_t timer = {.callback = connect_again, .name = "wifi retry"};
    if (!esp_netif_create_default_wifi_sta()) return "out of memory";
    if ((error = esp_wifi_init(&config)) || (error = esp_timer_create(&timer, &retry)) ||
        (error = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL)) ||
        (error = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL)))
      return message(error);
    prepared = true;
  }
  if ((error = esp_wifi_set_mode(WIFI_MODE_STA)) || (error = esp_wifi_start()))
    return message(error);
  /* Saving power makes every reply wait for a beacon, up to 100 ms or more. */
  esp_wifi_set_ps(WIFI_PS_NONE);
  started = true;
  return NULL;
}

static const char* connect_now(void) {
  wanted = true;
  reason = 0;
  status = WIFI_CONNECTING;
  esp_timer_stop(retry);
  esp_err_t error = esp_wifi_connect();
  return error == ESP_ERR_WIFI_CONN ? NULL : message(error);
}

const char* wifi_join(const char* name, const char* password) {
  wifi_config_t config = {0};
  size_t name_length = strlen(name), length = strlen(password);
  if (!name_length || name_length > sizeof config.sta.ssid)
    return "a network's name has 1 to 32 bytes";
  if (length && (length < 8 || length > 63)) return "a password has 8 to 63 characters";
  const char* error = start();
  if (error) return error;
  memcpy(config.sta.ssid, name, name_length);
  memcpy(config.sta.password, password, length);
  config.sta.threshold.authmode = length ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
  config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
  wanted = false;
  esp_wifi_disconnect();
  error = message(esp_wifi_set_config(WIFI_IF_STA, &config));
  return error ? error : connect_now();
}

static bool saved(wifi_config_t* config) {
  return esp_wifi_get_config(WIFI_IF_STA, config) == ESP_OK && config->sta.ssid[0];
}

const char* wifi_rejoin(void) {
  const char* error = start();
  if (error) return error;
  wifi_config_t config;
  if (!saved(&config)) return "no network has been joined yet";
  return wanted ? NULL : connect_now();
}

const char* wifi_forget(void) {
  const char* error = start();
  if (error) return error;
  wifi_config_t config = {0};
  wanted = false;
  status = WIFI_OFF;
  reason = 0;
  address[0] = 0;
  esp_timer_stop(retry);
  esp_wifi_disconnect();
  return message(esp_wifi_set_config(WIFI_IF_STA, &config));
}

const char* wifi_scan(void) {
  const char* error = start();
  if (error || scanning) return error;
  scanning = true;
  error = message(esp_wifi_scan_start(NULL, false));
  if (error) scanning = false;
  return error;
}

int wifi_scan_results(wifi_network* networks, size_t limit) {
  if (!started || scanning) return -1;
  uint16_t count = 20;
  wifi_ap_record_t* records = calloc(count, sizeof *records);
  if (!records || esp_wifi_scan_get_ap_records(&count, records) != ESP_OK) count = 0;
  size_t found = 0;
  for (size_t i = 0; i < count && found < limit; i++) {
    const char* name = (const char*)records[i].ssid;
    bool seen = !*name;
    for (size_t j = 0; j < found; j++) seen = seen || !strcmp(networks[j].name, name);
    if (seen) continue;
    networks[found] =
        (wifi_network){.signal = records[i].rssi, .locked = records[i].authmode != WIFI_AUTH_OPEN};
    strlcpy(networks[found++].name, name, sizeof networks->name);
  }
  free(records);
  return (int)found;
}

wifi_status wifi_state(char name[33], char shown[16]) {
  name[0] = shown[0] = 0;
  if (!started) return WIFI_OFF;
  wifi_config_t config;
  if (saved(&config)) {
    memcpy(name, config.sta.ssid, 32);
    name[32] = 0;
  }
  strlcpy(shown, address, 16);
  return status;
}

const char* wifi_problem(void) {
  switch (reason) {
    case 0: return NULL;
    case WIFI_REASON_NO_AP_FOUND: return "the network wasn't found";
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
      return "the network's security isn't supported";
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_AUTH_FAIL: return "the password may be wrong";
    case WIFI_REASON_BEACON_TIMEOUT: return "the signal was lost";
    default: return "the connection failed";
  }
}
