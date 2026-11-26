#include "evil_twin.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "spyscan_out.h"
#include <string.h>

static bool s_evil_on = false;

static uint32_t et_now_ms(void) {
  return (uint32_t)(esp_timer_get_time() / 1000);
}

esp_err_t evil_twin_start(const char *ssid) {
  if (!ssid || !ssid[0])
    ssid = "Free_WiFi_Portal";
  wifi_config_t ap = {0};
  strncpy((char *)ap.ap.ssid, ssid, sizeof(ap.ap.ssid) - 1);
  ap.ap.ssid_len = (uint8_t)strlen((char *)ap.ap.ssid);
  ap.ap.channel = 1;
  ap.ap.max_connection = 4;
  ap.ap.authmode = WIFI_AUTH_OPEN;

  esp_wifi_set_mode(WIFI_MODE_APSTA);
  esp_err_t e = esp_wifi_set_config(WIFI_IF_AP, &ap);
  if (e == ESP_OK) {
    s_evil_on = true;
    sc_out("I,%lu,evil,start,%s\n", (unsigned long)et_now_ms(), ssid);
  }
  return e;
}

void evil_twin_stop(void) {
  if (!s_evil_on)
    return;
  s_evil_on = false;
  esp_wifi_set_mode(WIFI_MODE_STA);
  sc_out("I,%lu,evil,stop\n", (unsigned long)et_now_ms());
}

bool evil_twin_active(void) { return s_evil_on; }
