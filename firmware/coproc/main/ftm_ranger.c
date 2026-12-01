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
    sc_out("W,%lu,ftm,status=%d\n",
           (unsigned long)(esp_timer_get_time() / 1000), (int)ev->status);
    esp_wifi_ftm_end_session();
    esp_wifi_set_max_tx_power(78);
    esp_wifi_set_promiscuous(true);
    s_ftm_busy = false;
    return;
  }

  static wifi_ftm_report_entry_t report_entries[FTM_MAX_ENTRIES];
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

  esp_wifi_set_max_tx_power(78);
  esp_wifi_set_promiscuous(true);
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

  /* FTM initiator on ESP32-S3 requires:
     1. Promiscuous OFF
     2. A prior scan so the internal AP cache knows the responder
     3. Channel set to match the responder */
  esp_wifi_set_promiscuous(false);

  /* Do a targeted scan to populate the AP cache with the FTM responder.
     Without this, esp_wifi_ftm_initiate_session returns NO_RESPONSE. */
  wifi_scan_config_t sc = {
      .channel = ch,
      .show_hidden = true,
      .scan_type = WIFI_SCAN_TYPE_ACTIVE,
      .scan_time.active.min = 100,
      .scan_time.active.max = 300,
  };
  esp_wifi_scan_start(&sc, true);
  /* Clear scan results (we just needed the cache population) */
  uint16_t ap_num = 0;
  esp_wifi_scan_get_ap_num(&ap_num);
  if (ap_num > 0) {
    uint16_t n = ap_num > 8 ? 8 : ap_num;
    wifi_ap_record_t *tmp = calloc(n, sizeof(wifi_ap_record_t));
    if (tmp) {
      esp_wifi_scan_get_ap_records(&n, tmp);
      free(tmp);
    }
  }

  esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW40);
  esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_ABOVE);
  esp_wifi_set_max_tx_power(32);
  wifi_ftm_initiator_cfg_t cfg = {0};
  memcpy(cfg.resp_mac, bssid, 6);
  cfg.channel = ch;
  cfg.frm_count = 32; /* 16 / 24 / 32 / 64 */
  cfg.burst_period = 2; /* 200 ms */

  esp_err_t e = esp_wifi_ftm_initiate_session(&cfg);
  if (e != ESP_OK) {
    sc_out("W,%lu,ftm,initiate_err=%d\n",
           (unsigned long)(esp_timer_get_time() / 1000), (int)e);
    esp_wifi_set_promiscuous(true);
    s_ftm_busy = false;
  }
  return e;
}
