#include "evil_twin.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "spyscan_out.h"
#include <stdlib.h>
#include <string.h>

static bool s_evil_on = false;
static bool s_evt_reg = false;
static httpd_handle_t s_httpd = NULL;

static uint32_t et_now_ms(void) {
  return (uint32_t)(esp_timer_get_time() / 1000);
}

static void et_wifi_evt(void *arg, esp_event_base_t base, int32_t id,
                        void *data) {
  (void)arg;
  if (!s_evil_on)
    return;
  if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
    wifi_event_ap_staconnected_t *ev = (wifi_event_ap_staconnected_t *)data;
    sc_out("I,%lu,evil_client,%02x:%02x:%02x:%02x:%02x:%02x\n",
           (unsigned long)et_now_ms(), ev->mac[0], ev->mac[1], ev->mac[2],
           ev->mac[3], ev->mac[4], ev->mac[5]);
  }
}

static esp_err_t portal_get_handler(httpd_req_t *req) {
  static const char html[] =
      "<!DOCTYPE html><html><head><title>Captive Portal</title></head>"
      "<body><h1>SpyScan Captive Portal</h1>"
      "<p>Authentication required.</p></body></html>";
  httpd_resp_set_type(req, "text/html");
  return httpd_resp_send(req, html, HTTPD_RESP_USE_STRLEN);
}

static void set_rfc8910_ie(bool enable) {
  if (!enable) {
    esp_wifi_set_vendor_ie(false, WIFI_VND_IE_TYPE_BEACON, WIFI_VND_IE_ID_0,
                           NULL);
    esp_wifi_set_vendor_ie(false, WIFI_VND_IE_TYPE_PROBE_RESP,
                           WIFI_VND_IE_ID_0, NULL);
    return;
  }
  static const char uri[] = "http://192.168.4.1/portal";
  size_t plen = sizeof(uri) - 1;
  uint8_t buf[sizeof(vendor_ie_data_t) + 32] = {0};
  vendor_ie_data_t *vnd = (vendor_ie_data_t *)buf;
  vnd->element_id = WIFI_VENDOR_IE_ELEMENT_ID;
  vnd->length = (uint8_t)(4 + plen);
  vnd->vendor_oui[0] = 0x53; /* 'S' */
  vnd->vendor_oui[1] = 0x50; /* 'P' */
  vnd->vendor_oui[2] = 0x59; /* 'Y' */
  vnd->vendor_oui_type = 0x89; /* RFC 8910 captive portal URI */
  memcpy(vnd->payload, uri, plen);
  esp_wifi_set_vendor_ie(false, WIFI_VND_IE_TYPE_BEACON, WIFI_VND_IE_ID_0,
                         NULL);
  esp_wifi_set_vendor_ie(false, WIFI_VND_IE_TYPE_PROBE_RESP, WIFI_VND_IE_ID_0,
                         NULL);
  esp_wifi_set_vendor_ie(true, WIFI_VND_IE_TYPE_BEACON, WIFI_VND_IE_ID_0, vnd);
  esp_wifi_set_vendor_ie(true, WIFI_VND_IE_TYPE_PROBE_RESP, WIFI_VND_IE_ID_0,
                         vnd);
}

esp_err_t evil_twin_start(const char *ssid) {
  if (!ssid || !ssid[0])
    ssid = "Free_WiFi_Portal";
  if (!s_evt_reg) {
    esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_AP_STACONNECTED,
                               &et_wifi_evt, NULL);
    s_evt_reg = true;
  }
  wifi_config_t ap = {0};
  strncpy((char *)ap.ap.ssid, ssid, sizeof(ap.ap.ssid) - 1);
  ap.ap.ssid_len = (uint8_t)strlen((char *)ap.ap.ssid);
  ap.ap.channel = 1;
  ap.ap.beacon_interval = 100;
  ap.ap.max_connection = 4;
  ap.ap.authmode = WIFI_AUTH_OPEN;

  esp_wifi_set_promiscuous(false);
  esp_wifi_set_mode(WIFI_MODE_APSTA);
  esp_err_t e = esp_wifi_set_config(WIFI_IF_AP, &ap);
  if (e == ESP_OK) {
    esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);
    set_rfc8910_ie(true);
    if (!s_httpd) {
      httpd_config_t hcfg = HTTPD_DEFAULT_CONFIG();
      hcfg.uri_match_fn = httpd_uri_match_wildcard;
      if (httpd_start(&s_httpd, &hcfg) == ESP_OK) {
        httpd_uri_t root = {
            .uri = "/*",
            .method = HTTP_GET,
            .handler = portal_get_handler,
        };
        httpd_register_uri_handler(s_httpd, &root);
      }
    }
    s_evil_on = true;
    sc_out("I,%lu,evil,start,%s\n", (unsigned long)et_now_ms(), ssid);
  }
  return e;
}

void evil_twin_stop(void) {
  if (!s_evil_on)
    return;
  s_evil_on = false;
  if (s_httpd) {
    httpd_stop(s_httpd);
    s_httpd = NULL;
  }
  set_rfc8910_ie(false);
  esp_wifi_set_mode(WIFI_MODE_STA);
  esp_wifi_set_promiscuous(true);
  sc_out("I,%lu,evil,stop\n", (unsigned long)et_now_ms());
}

bool evil_twin_active(void) { return s_evil_on; }
