#include "ftm_ranger.h"
#include "esp_event.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "spyscan_out.h"
#include <string.h>

#define FTM_MAX_ENTRIES 64
static volatile bool s_ftm_busy = false;

bool ftm_busy(void) { return s_ftm_busy; }

static void ftm_report_handler(void *arg, esp_event_base_t base, int32_t id,
                               void *data) {
  if (id != WIFI_EVENT_FTM_REPORT)
    return;

  wifi_event_ftm_report_t *ev = (wifi_event_ftm_report_t *)data;
  if (ev->status != FTM_STATUS_SUCCESS) {
    s_ftm_busy = false;
    return;
  }

  wifi_ftm_report_entry_t report_entries[FTM_MAX_ENTRIES];
  int8_t first_rssi = 0;
  uint8_t num_entries = ev->ftm_report_num_entries;
  if (num_entries > FTM_MAX_ENTRIES)
    num_entries = FTM_MAX_ENTRIES;

  if (num_entries > 0 &&
      esp_wifi_ftm_get_report(report_entries, num_entries) == ESP_OK) {
    first_rssi = report_entries[0].rssi;
  }

  sc_out("R,%lu,%02x:%02x:%02x:%02x:%02x:%02x,%lu,%lu,%d,%u\n",
         (unsigned long)(esp_timer_get_time() / 1000), ev->peer_mac[0],
         ev->peer_mac[1], ev->peer_mac[2], ev->peer_mac[3], ev->peer_mac[4],
         ev->peer_mac[5], (unsigned long)ev->rtt_est,
         (unsigned long)ev->dist_est, (int)first_rssi, num_entries);

  s_ftm_busy = false;
}

esp_err_t ftm_begin(void) {
  return esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_FTM_REPORT,
                                    ftm_report_handler, NULL);
}

esp_err_t ftm_range(const uint8_t *bssid, uint8_t ch) {
  if (s_ftm_busy)
    return ESP_ERR_INVALID_STATE;
  s_ftm_busy = true;

  wifi_ftm_initiator_cfg_t cfg = {0};
  memcpy(cfg.resp_mac, bssid, 6);
  cfg.channel = ch;
  cfg.frm_count = 32; /* 16 / 24 / 32 / 64; 32 is the accuracy sweet spot */
  cfg.burst_period = 2;

  esp_err_t e = esp_wifi_ftm_initiate_session(&cfg);
  if (e != ESP_OK)
    s_ftm_busy = false;
  return e;
}
