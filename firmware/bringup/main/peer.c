#include "peer.h"
#include "board_pins.h"
#include "ir_probe.h"
#include "optical.h"
#include "report.h"
#include "uart_rx.h"
#include "sdkconfig.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef CONFIG_SPYSCAN_PEER
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "nvs_flash.h"
#ifdef CONFIG_BT_ENABLED
#include "esp_bt.h"
#include "esp_bt_device.h"
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_gatts_api.h"
#endif

static bool s_wifi_up = false;
static bool s_ap_active = false;
static bool s_sta_connected = false;
static uint8_t s_ap_bssid[6] = {0};
static uint8_t s_sta_ch = 1;

static volatile bool s_wait_disconn = false;
static char s_assert_id[16] = {0};
static uint32_t s_assert_start_ms = 0;
static uint32_t s_assert_timeout_ms = 0;

static uint32_t peer_now_ms(void) {
  return (uint32_t)(esp_timer_get_time() / 1000);
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id,
                               void *data) {
  (void)arg;
  if (base == WIFI_EVENT) {
    if (id == WIFI_EVENT_STA_CONNECTED) {
      s_sta_connected = true;
      wifi_event_sta_connected_t *ev = (wifi_event_sta_connected_t *)data;
      s_sta_ch = ev->channel;
      printf("PG,%lu,sta,1,connected_ch%u\n", (unsigned long)peer_now_ms(),
             ev->channel);
    } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
      s_sta_connected = false;
      wifi_event_sta_disconnected_t *ev = (wifi_event_sta_disconnected_t *)data;
      uint32_t dt = peer_now_ms() - s_assert_start_ms;
      printf("PG,%lu,sta,0,disconnected_reason_%u\n",
             (unsigned long)peer_now_ms(), ev->reason);
      if (s_wait_disconn && dt <= s_assert_timeout_ms) {
        s_wait_disconn = false;
        printf("SE,%s,PASS,disconnected_in_%lums\n", s_assert_id,
               (unsigned long)dt);
      }
    } else if (id == WIFI_EVENT_AP_STACONNECTED) {
      printf("PG,%lu,ap,1,sta_joined\n", (unsigned long)peer_now_ms());
    } else if (id == WIFI_EVENT_AP_STADISCONNECTED) {
      printf("PG,%lu,ap,0,sta_left\n", (unsigned long)peer_now_ms());
    }
  } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
    printf("PG,%lu,sta,1,got_ip\n", (unsigned long)peer_now_ms());
  }
}

static void ensure_wifi(void) {
  if (s_wifi_up)
    return;
  esp_err_t ret = nvs_flash_init();
  if (ret == ESP_ERR_NVS_NO_FREE_PAGES ||
      ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    nvs_flash_init();
  }
  esp_netif_init();
  esp_event_loop_create_default();
  esp_netif_t *ap_netif = esp_netif_create_default_wifi_ap();
  esp_netif_create_default_wifi_sta();
  if (ap_netif) {
    /* Use 192.168.5.1/24 on peer AP so STA connections to coproc's
       192.168.4.1/24 SoftAP don't collide in lwIP routing. */
    esp_netif_dhcps_stop(ap_netif);
    esp_netif_ip_info_t ip = {0};
    IP4_ADDR(&ip.ip, 192, 168, 5, 1);
    IP4_ADDR(&ip.gw, 192, 168, 5, 1);
    IP4_ADDR(&ip.netmask, 255, 255, 255, 0);
    esp_netif_set_ip_info(ap_netif, &ip);
    esp_netif_dhcps_start(ap_netif);
  }

  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&cfg));
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                             &wifi_event_handler, NULL));
  ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                             &wifi_event_handler, NULL));
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
  ESP_ERROR_CHECK(esp_wifi_start());
  esp_wifi_set_ps(WIFI_PS_NONE);
  esp_wifi_set_max_tx_power(32);
  esp_wifi_get_mac(WIFI_IF_AP, s_ap_bssid);
  s_wifi_up = true;
  printf("PG,%lu,wifi,1,bssid=%02x:%02x:%02x:%02x:%02x:%02x\n",
         (unsigned long)peer_now_ms(), s_ap_bssid[0], s_ap_bssid[1],
         s_ap_bssid[2], s_ap_bssid[3], s_ap_bssid[4], s_ap_bssid[5]);
}

static void peer_ap_start(const char *ssid, const char *psk, bool hidden) {
  ensure_wifi();
  wifi_config_t ap = {0};
  strncpy((char *)ap.ap.ssid, ssid, sizeof(ap.ap.ssid) - 1);
  ap.ap.ssid_len = (uint8_t)strlen((char *)ap.ap.ssid);
  strncpy((char *)ap.ap.password, psk, sizeof(ap.ap.password) - 1);
  ap.ap.channel = 1;
  ap.ap.beacon_interval = 100;
  ap.ap.max_connection = 4;
  ap.ap.ssid_hidden = hidden ? 1 : 0;
  ap.ap.authmode =
      strlen(psk) >= 8 ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
#ifdef CONFIG_ESP_WIFI_FTM_RESPONDER_SUPPORT
  ap.ap.ftm_responder = true;
#endif
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
#ifdef CONFIG_ESP_WIFI_FTM_RESPONDER_SUPPORT
  esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW40);
#endif
  esp_wifi_set_max_tx_power(32);
  s_ap_active = true;
  esp_wifi_get_mac(WIFI_IF_AP, s_ap_bssid);
  printf("PG,%lu,ap,1,ssid=%s,bssid=%02x:%02x:%02x:%02x:%02x:%02x,hidden=%d\n",
         (unsigned long)peer_now_ms(), ssid, s_ap_bssid[0], s_ap_bssid[1],
         s_ap_bssid[2], s_ap_bssid[3], s_ap_bssid[4], s_ap_bssid[5],
         hidden ? 1 : 0);
}

static void peer_sta_connect(const char *ssid, const char *psk) {
  ensure_wifi();
  wifi_config_t sta = {0};
  strncpy((char *)sta.sta.ssid, ssid, sizeof(sta.sta.ssid) - 1);
  strncpy((char *)sta.sta.password, psk, sizeof(sta.sta.password) - 1);
  ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
  esp_wifi_connect();
  printf("PG,%lu,sta,1,connecting=%s\n", (unsigned long)peer_now_ms(), ssid);
}

static void peer_scan_dump(void) {
  ensure_wifi();
  wifi_scan_config_t sc = {.show_hidden = true};
  if (esp_wifi_scan_start(&sc, true) != ESP_OK) {
    printf("PG,%lu,scan,0,err\n", (unsigned long)peer_now_ms());
    return;
  }
  uint16_t n = 0;
  esp_wifi_scan_get_ap_num(&n);
  if (n > 32)
    n = 32;
  static wifi_ap_record_t recs[32];
  if (n > 0 && esp_wifi_scan_get_ap_records(&n, recs) == ESP_OK) {
    for (uint16_t i = 0; i < n; i++) {
      printf("A,%lu,%u,%02x:%02x:%02x:%02x:%02x:%02x,%d,%s\n",
             (unsigned long)peer_now_ms(), recs[i].primary,
             recs[i].bssid[0], recs[i].bssid[1], recs[i].bssid[2],
             recs[i].bssid[3], recs[i].bssid[4], recs[i].bssid[5],
             recs[i].rssi, (char *)recs[i].ssid);
    }
  }
  printf("PG,%lu,scan,1,count=%u\n", (unsigned long)peer_now_ms(), n);
}

static volatile int s_stream_kbps = 0;
static volatile float s_mod_hz = 0.0f;
static volatile int s_mod_depth = 0;
static uint32_t s_mod_t0 = 0;
static TaskHandle_t s_stream_task = NULL;

static void peer_stream_task(void *arg) {
  (void)arg;
  uint8_t frame[64] = {0};
  frame[0] = 0x08; /* Data */
  frame[1] = 0x02; /* FromDS */
  static const uint8_t da[6] = {0x02, 0x53, 0x50, 0x59, 0x00, 0x01};
  memcpy(frame + 4, da, 6); /* Unicast DA so 802.11g OFDM rate is used */
  int8_t last_pwr = 80;
  for (;;) {
    if (s_stream_kbps > 0 && s_wifi_up) {
      if (s_mod_hz > 0.01f && s_mod_depth > 0) {
        float dt = (float)(peer_now_ms() - s_mod_t0) / 1000.0f;
        float s = sinf(2.0f * (float)M_PI * s_mod_hz * dt);
        int pwr = 44 + (int)(s * 36.0f); /* 8..80 (2..20 dBm) */
        if (pwr < 8) pwr = 8;
        if (pwr > 80) pwr = 80;
        if (pwr != last_pwr) {
          esp_wifi_set_max_tx_power((int8_t)pwr);
          last_pwr = (int8_t)pwr;
        }
      }
      memcpy(frame + 10, s_ap_bssid, 6);
      memcpy(frame + 16, s_ap_bssid, 6);
      esp_wifi_80211_tx(WIFI_IF_AP, frame, sizeof(frame), false);
      vTaskDelay(pdMS_TO_TICKS(10));
    } else {
      if (last_pwr != 80 && s_wifi_up) {
        esp_wifi_set_max_tx_power(80);
        last_pwr = 80;
      }
      vTaskDelay(pdMS_TO_TICKS(50));
    }
  }
}

static void peer_stream_set(int kbps) {
  if (kbps > 0) {
    ensure_wifi();
    esp_wifi_config_80211_tx_rate(WIFI_IF_AP, WIFI_PHY_RATE_6M);
    if (!s_stream_task) {
      xTaskCreate(peer_stream_task, "pstream", 2048, NULL, 3, &s_stream_task);
    }
  }
  s_stream_kbps = kbps;
  printf("PG,%lu,stream,%d,ok\n", (unsigned long)peer_now_ms(), kbps);
}

static volatile bool s_ie_found = false;
static char s_ie_ssid[33] = {0};

#define WIT_CAP 128
#define WIT_WIN_MS 10000U
typedef enum {
  WIT_BEACON = 0,
  WIT_DEAUTH,
  WIT_CSA,
  WIT_PROBE_RESP,
  WIT_BLE_ADV,
  WIT_BLE_FINDMY,
  WIT_RF_ENERGY,
  WIT_KIND_COUNT
} wit_kind_t;

static const char *const s_wit_names[WIT_KIND_COUNT] = {
    "beacon", "deauth", "csa", "probe_resp", "ble_adv", "ble_findmy", "rf_energy",
};

static uint32_t s_wit_ts[WIT_KIND_COUNT][WIT_CAP];
static uint16_t s_wit_head[WIT_KIND_COUNT];
static volatile bool s_witness_on = false;
static volatile wit_kind_t s_witness_kind = WIT_BEACON;
static TaskHandle_t s_wit_task = NULL;

static void wit_record(wit_kind_t k) {
  if ((int)k < 0 || k >= WIT_KIND_COUNT) return;
  uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
  uint16_t idx = s_wit_head[k] % WIT_CAP;
  s_wit_ts[k][idx] = now;
  s_wit_head[k] = (uint16_t)(s_wit_head[k] + 1);
}

static uint32_t wit_count_10s(wit_kind_t k) {
  uint32_t now = (uint32_t)(esp_timer_get_time() / 1000ULL);
  uint32_t c = 0;
  for (int i = 0; i < WIT_CAP; i++) {
    uint32_t t = s_wit_ts[k][i];
    if (t > 0 && (now - t) <= WIT_WIN_MS) c++;
  }
  return c;
}

static void peer_witness_promisc_cb(void *buf, wifi_promiscuous_pkt_type_t type) {
  const wifi_promiscuous_pkt_t *pkt = (const wifi_promiscuous_pkt_t *)buf;
  if (!pkt) return;
  if (pkt->rx_ctrl.rssi > -65) wit_record(WIT_RF_ENERGY);
  if (type != WIFI_PKT_MGMT) return;
  const uint8_t *h = pkt->payload;
  int len = pkt->rx_ctrl.sig_len;
  if (len < 24) return;
  uint8_t st = h[0] & 0xFC;
  if (st == 0x80) wit_record(WIT_BEACON);
  else if (st == 0xC0 || st == 0xA0) wit_record(WIT_DEAUTH);
  else if (st == 0x50) wit_record(WIT_PROBE_RESP);
  if ((st == 0x80 || st == 0xD0) && len >= 38) {
    int off = (st == 0x80) ? 36 : 26;
    while (off + 2 <= len) {
      uint8_t id = h[off], il = h[off + 1];
      if (off + 2 + il > len) break;
      if (id == 0x25) { wit_record(WIT_CSA); break; }
      off += 2 + il;
    }
  }
}

static void peer_witness_task(void *arg) {
  (void)arg;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(1000));
    if (s_witness_on) {
      wit_kind_t k = s_witness_kind;
      printf("WIT,%s,%lu\n", s_wit_names[k], (unsigned long)wit_count_10s(k));
    }
  }
}

static void peer_ie_promisc_cb(void *buf, wifi_promiscuous_pkt_type_t type) {
  peer_witness_promisc_cb(buf, type);
  if (type != WIFI_PKT_MGMT || s_ie_found)
    return;
  const wifi_promiscuous_pkt_t *pkt = (const wifi_promiscuous_pkt_t *)buf;
  const uint8_t *h = pkt->payload;
  int len = pkt->rx_ctrl.sig_len;
  if (len < 40 || h[0] != 0x80)
    return;
  /* Check SSID matches s_ie_ssid */
  if (h[36] == 0x00 && h[37] == strlen(s_ie_ssid) &&
      memcmp(h + 38, s_ie_ssid, h[37]) == 0) {
    /* Scan remaining IEs for RFC 8910 portal URI vendor IE */
    static const char needle[] = "http://192.168.4.1/portal";
    size_t nlen = sizeof(needle) - 1;
    for (int i = 38 + h[37]; i + (int)nlen <= len; i++) {
      if (memcmp(h + i, needle, nlen) == 0) {
        s_ie_found = true;
        break;
      }
    }
  }
}

static void peer_http_get(const char *ip) {
  struct sockaddr_in addr = {0};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(80);
  addr.sin_addr.s_addr = inet_addr(ip);
  int fd = socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0) {
    printf("PG,%lu,http,0,sock_err\n", (unsigned long)peer_now_ms());
    return;
  }
  struct timeval tv = {.tv_sec = 4, .tv_usec = 0};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
  if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
    close(fd);
    printf("PG,%lu,http,0,conn_err\n", (unsigned long)peer_now_ms());
    return;
  }
  char req[128];
  snprintf(req, sizeof(req), "GET / HTTP/1.0\r\nHost: %s\r\n\r\n", ip);
  send(fd, req, strlen(req), 0);
  char resp[512] = {0};
  int tot = 0, r;
  while (tot < (int)sizeof(resp) - 1 &&
         (r = recv(fd, resp + tot, sizeof(resp) - 1 - tot, 0)) > 0) {
    tot += r;
  }
  close(fd);
  if (strstr(resp, "200") && strstr(resp, "SpyScan Captive Portal")) {
    printf("PG,%lu,http,200,portal\n", (unsigned long)peer_now_ms());
  } else {
    printf("PG,%lu,http,0,bad_resp_%d\n", (unsigned long)peer_now_ms(), tot);
  }
}

#ifdef CONFIG_BT_ENABLED
static bool s_peer_bt_up = false;
static volatile bool s_peer_saw_apple = false;
static volatile bool s_peer_saw_findmy = false;
static volatile bool s_peer_ble_scanning = false;
static uint32_t s_findmy_keys[32];
static volatile int s_findmy_key_cnt = 0;
static uint16_t s_gatts_svc_handle = 0;

static void peer_ble_gap_cb(esp_gap_ble_cb_event_t event,
                            esp_ble_gap_cb_param_t *param) {
  if (event == ESP_GAP_BLE_SET_EXT_SCAN_PARAMS_COMPLETE_EVT &&
      s_peer_ble_scanning) {
    esp_ble_gap_start_ext_scan(0, 0);
  } else if (event == ESP_GAP_BLE_EXT_ADV_REPORT_EVT &&
             s_peer_ble_scanning) {
    wit_record(WIT_BLE_ADV);
    const uint8_t *d = param->ext_adv_report.params.adv_data;
    int len = param->ext_adv_report.params.adv_data_len;
    for (int i = 0; i + 4 <= len;) {
      uint8_t flen = d[i];
      if (!flen || i + 1 + flen > len)
        break;
      if (d[i + 1] == 0xFF && flen >= 4 && d[i + 2] == 0x4C &&
          d[i + 3] == 0x00) {
        s_peer_saw_apple = true;
        if (flen >= 5 && d[i + 4] == 0x12) {
          s_peer_saw_findmy = true;
          wit_record(WIT_BLE_FINDMY);
          if (flen >= 11 && s_findmy_key_cnt < 32) {
            uint32_t k = ((uint32_t)d[i + 7] << 24) |
                         ((uint32_t)d[i + 8] << 16) |
                         ((uint32_t)d[i + 9] << 8) | (uint32_t)d[i + 10];
            bool seen = false;
            for (int j = 0; j < s_findmy_key_cnt; j++) {
              if (s_findmy_keys[j] == k) { seen = true; break; }
            }
            if (!seen) {
              s_findmy_keys[s_findmy_key_cnt++] = k;
            }
          }
        }
      }
      i += 1 + flen;
    }
  }
}

static void peer_gatts_cb(esp_gatts_cb_event_t event, esp_gatt_if_t gatts_if,
                          esp_ble_gatts_cb_param_t *param) {
  if (event == ESP_GATTS_REG_EVT) {
    esp_gatt_srvc_id_t sid = {
        .is_primary = true,
        .id.inst_id = 0,
        .id.uuid = {.len = ESP_UUID_LEN_16, .uuid.uuid16 = 0x180F},
    };
    esp_ble_gatts_create_service(gatts_if, &sid, 4);
  } else if (event == ESP_GATTS_CREATE_EVT) {
    s_gatts_svc_handle = param->create.service_handle;
    esp_ble_gatts_start_service(s_gatts_svc_handle);
    esp_bt_uuid_t cu = {.len = ESP_UUID_LEN_16, .uuid.uuid16 = 0x2A19};
    uint8_t val = 99;
    esp_attr_value_t av = {.attr_max_len = 1, .attr_len = 1, .attr_value = &val};
    esp_ble_gatts_add_char(s_gatts_svc_handle, &cu, ESP_GATT_PERM_READ,
                           ESP_GATT_CHAR_PROP_BIT_READ, &av, NULL);
  }
}

static void peer_ble_ensure(void) {
  if (s_peer_bt_up)
    return;
  esp_err_t r = nvs_flash_init();
  if (r == ESP_ERR_NVS_NO_FREE_PAGES || r == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    nvs_flash_init();
  }
  esp_bt_controller_config_t cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
  esp_bt_controller_init(&cfg);
  esp_bt_controller_enable(ESP_BT_MODE_BLE);
  esp_bluedroid_init();
  esp_bluedroid_enable();
  esp_ble_gap_register_callback(peer_ble_gap_cb);
  esp_ble_gatts_register_callback(peer_gatts_cb);
  esp_ble_gatts_app_register(0);
  s_peer_bt_up = true;
}

static void peer_ble_ext_adv_send(const uint8_t *raw, size_t len, bool connectable,
                                  const uint8_t *rand_mac) {
  esp_ble_gap_ext_adv_params_t ap = {
      .type = connectable ? ESP_BLE_GAP_SET_EXT_ADV_PROP_LEGACY_IND
                          : ESP_BLE_GAP_SET_EXT_ADV_PROP_LEGACY_NONCONN,
      .interval_min = 0x20,
      .interval_max = 0x20,
      .channel_map = ADV_CHNL_ALL,
      .own_addr_type = rand_mac ? BLE_ADDR_TYPE_RANDOM : BLE_ADDR_TYPE_PUBLIC,
      .filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
      .primary_phy = ESP_BLE_GAP_PHY_1M,
      .secondary_phy = ESP_BLE_GAP_PHY_1M,
      .sid = 0,
  };
  esp_ble_gap_ext_adv_set_params(0, &ap);
  if (rand_mac)
    esp_ble_gap_ext_adv_set_rand_addr(0, (uint8_t *)rand_mac);
  esp_ble_gap_config_ext_adv_data_raw(0, (uint16_t)len, (uint8_t *)raw);
  vTaskDelay(pdMS_TO_TICKS(15));
  esp_ble_gap_ext_adv_t ext = {.instance = 0, .duration = 0, .max_events = 0};
  esp_ble_gap_ext_adv_start(1, &ext);
}
#endif

void peer_init(void) {
  printf("I,%lu,peer,ready,CONFIG_SPYSCAN_PEER=1\n",
         (unsigned long)peer_now_ms());
}

bool peer_handle_command(const char *line) {
  if (!line || strncmp(line, "peer ", 5) != 0)
    return false;
  const char *cmd = line + 5;

  if (strcmp(cmd, "reset") == 0) {
    s_stream_kbps = 0;
    s_wait_disconn = false;
    if (s_wifi_up) {
      esp_wifi_disconnect();
    }
    printf("PG,%lu,reset,1,ok\n", (unsigned long)peer_now_ms());
  } else if (strncmp(cmd, "ap start ", 9) == 0) {
    char ssid[33] = {0}, psk[65] = {0};
    if (sscanf(cmd + 9, "%32s %64s", ssid, psk) >= 1) {
      peer_ap_start(ssid, psk, false);
    }
  } else if (strncmp(cmd, "ap wpa3 ", 8) == 0) {
    char ssid[33] = {0}, psk[65] = {0};
    if (sscanf(cmd + 8, "%32s %64s", ssid, psk) >= 2) {
      ensure_wifi();
      wifi_config_t ap = {0};
      strncpy((char *)ap.ap.ssid, ssid, sizeof(ap.ap.ssid) - 1);
      ap.ap.ssid_len = (uint8_t)strlen((char *)ap.ap.ssid);
      strncpy((char *)ap.ap.password, psk, sizeof(ap.ap.password) - 1);
      ap.ap.channel = 1;
      ap.ap.beacon_interval = 100;
      ap.ap.max_connection = 4;
      ap.ap.authmode = WIFI_AUTH_WPA3_PSK;
      ap.ap.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
      ap.ap.pmf_cfg.capable = true;
      ap.ap.pmf_cfg.required = true;
      ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));
      esp_wifi_get_mac(WIFI_IF_AP, s_ap_bssid);
      printf("PG,%lu,ap,1,ssid=%s,bssid=%02x:%02x:%02x:%02x:%02x:%02x,wpa3=1\n",
             (unsigned long)peer_now_ms(), ssid, s_ap_bssid[0], s_ap_bssid[1],
             s_ap_bssid[2], s_ap_bssid[3], s_ap_bssid[4], s_ap_bssid[5]);
    }
  } else if (strcmp(cmd, "ap stop") == 0) {
    s_ap_active = false;
    printf("PG,%lu,ap,0,stopped\n", (unsigned long)peer_now_ms());
  } else if (strncmp(cmd, "hidden start ", 13) == 0) {
    char ssid[33] = {0}, psk[65] = {0};
    if (sscanf(cmd + 13, "%32s %64s", ssid, psk) >= 1) {
      peer_ap_start(ssid, psk, true);
    }
  } else if (strncmp(cmd, "sta connect ", 12) == 0) {
    char ssid[33] = {0}, psk[65] = {0};
    if (sscanf(cmd + 12, "%32s %64s", ssid, psk) >= 1) {
      peer_sta_connect(ssid, psk);
    }
  } else if (strncmp(cmd, "probe ", 6) == 0) {
    char ssid[33] = {0};
    int n = 3;
    if (sscanf(cmd + 6, "%32s %d", ssid, &n) >= 1) {
      ensure_wifi();
      wifi_scan_config_t sc = {.ssid = (uint8_t *)ssid, .show_hidden = true};
      for (int i = 0; i < (n < 1 ? 1 : (n > 5 ? 5 : n)); i++) {
        esp_wifi_scan_start(&sc, true);
      }
      printf("PG,%lu,probe,1,ssid=%s\n", (unsigned long)peer_now_ms(), ssid);
    }
  } else if (strcmp(cmd, "sta disconnect") == 0) {
    if (s_wifi_up)
      esp_wifi_disconnect();
  } else if (strcmp(cmd, "scan dump") == 0) {
    peer_scan_dump();
  } else if (strncmp(cmd, "ftm responder ", 14) == 0) {
    bool on = (strncmp(cmd + 14, "on", 2) == 0);
    if (on) {
      ensure_wifi();
      esp_wifi_set_mode(WIFI_MODE_AP);
#ifdef CONFIG_ESP_WIFI_FTM_RESPONDER_SUPPORT
      /* Compensate for near-zero bench distance so raw RTT doesn't underflow */
      esp_wifi_ftm_resp_set_offset(-30);
#endif
      peer_ap_start("SpyScanFTM", "spy12345", false);
    } else {
      esp_wifi_set_mode(WIFI_MODE_APSTA);
    }
    printf("PG,%lu,ftm_responder,%d,ok\n", (unsigned long)peer_now_ms(),
           on ? 1 : 0);
  } else if (strncmp(cmd, "stream ", 7) == 0) {
    peer_stream_set(atoi(cmd + 7));
  } else if (strncmp(cmd, "check_ie ", 9) == 0) {
    ensure_wifi();
    strncpy(s_ie_ssid, cmd + 9, sizeof(s_ie_ssid) - 1);
    s_ie_ssid[sizeof(s_ie_ssid) - 1] = 0;
    s_ie_found = false;
    esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);
    esp_wifi_set_promiscuous_rx_cb(peer_ie_promisc_cb);
    esp_wifi_set_promiscuous(true);
    for (int i = 0; i < 30 && !s_ie_found; i++) {
      vTaskDelay(pdMS_TO_TICKS(100));
    }
    esp_wifi_set_promiscuous(false);
    esp_wifi_set_promiscuous_rx_cb(NULL);
    printf("PG,%lu,ie,%d,%s\n", (unsigned long)peer_now_ms(),
           s_ie_found ? 1 : 0, s_ie_found ? "rfc8910" : "missing");
  } else if (strncmp(cmd, "http get ", 9) == 0) {
    peer_http_get(cmd + 9);
#ifdef CONFIG_BT_ENABLED
  } else if (strcmp(cmd, "ble init") == 0) {
    peer_ble_ensure();
    uint8_t mac[6] = {0};
    esp_ble_gap_get_local_used_addr(mac, &(uint8_t){0});
    const uint8_t *bm = esp_bt_dev_get_address();
    if (bm) memcpy(mac, bm, 6);
    printf("PG,%lu,ble,1,%02x:%02x:%02x:%02x:%02x:%02x\n",
           (unsigned long)peer_now_ms(), mac[0], mac[1], mac[2], mac[3],
           mac[4], mac[5]);
  } else if (strcmp(cmd, "ble airtag") == 0) {
    peer_ble_ensure();
    static const uint8_t airtag[31] = {
        0x1E, 0xFF, 0x4C, 0x00, 0x12, 0x19, 0x00, 0xAA, 0xBB, 0xCC, 0xDD,
        0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0x01, 0x02,
        0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B};
    static const uint8_t rmac[6] = {0xD2, 0x53, 0x50, 0x59, 0x00, 0x40};
    peer_ble_ext_adv_send(airtag, sizeof(airtag), false, rmac);
    printf("PG,%lu,ble_airtag,1,ok\n", (unsigned long)peer_now_ms());
  } else if (strcmp(cmd, "ble gatt") == 0) {
    peer_ble_ensure();
    static const uint8_t adv[13] = {0x02, 0x01, 0x06, 0x08, 0x09, 'S', 'p',
                                    'y',  'P',  'e',  'e',  'r',  0x00};
    peer_ble_ext_adv_send(adv, 12, true, NULL);
    printf("PG,%lu,ble_gatt,1,ok\n", (unsigned long)peer_now_ms());
  } else if (strncmp(cmd, "ble scan ", 9) == 0) {
    peer_ble_ensure();
    int ms = atoi(cmd + 9);
    if (ms < 500) ms = 2000;
    s_peer_saw_apple = false;
    s_peer_saw_findmy = false;
    s_peer_ble_scanning = true;
    static esp_ble_ext_scan_params_t sp = {
        .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
        .filter_policy = BLE_SCAN_FILTER_ALLOW_ALL,
        .scan_duplicate = BLE_SCAN_DUPLICATE_DISABLE,
        .cfg_mask = ESP_BLE_GAP_EXT_SCAN_CFG_UNCODE_MASK,
        .uncoded_cfg = {.scan_type = BLE_SCAN_TYPE_PASSIVE,
                        .scan_interval = 0x50,
                        .scan_window = 0x30},
    };
    esp_ble_gap_set_ext_scan_params(&sp);
    for (int i = 0; i < ms / 100 && !(s_peer_saw_apple && s_peer_saw_findmy); i++) {
      vTaskDelay(pdMS_TO_TICKS(100));
    }
    s_peer_ble_scanning = false;
    esp_ble_gap_stop_ext_scan();
    printf("PG,%lu,ble_scan,apple=%d,findmy=%d\n", (unsigned long)peer_now_ms(),
           s_peer_saw_apple ? 1 : 0, s_peer_saw_findmy ? 1 : 0);
  } else if (strncmp(cmd, "ble findmy_count ", 17) == 0) {
    peer_ble_ensure();
    int ms = atoi(cmd + 17);
    if (ms < 1000) ms = 5000;
    s_peer_saw_apple = false;
    s_peer_saw_findmy = false;
    s_findmy_key_cnt = 0;
    s_peer_ble_scanning = true;
    static esp_ble_ext_scan_params_t sp = {
        .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
        .filter_policy = BLE_SCAN_FILTER_ALLOW_ALL,
        .scan_duplicate = BLE_SCAN_DUPLICATE_DISABLE,
        .cfg_mask = ESP_BLE_GAP_EXT_SCAN_CFG_UNCODE_MASK,
        .uncoded_cfg = {.scan_type = BLE_SCAN_TYPE_PASSIVE,
                        .scan_interval = 0x50,
                        .scan_window = 0x30},
    };
    esp_ble_gap_set_ext_scan_params(&sp);
    vTaskDelay(pdMS_TO_TICKS(ms));
    s_peer_ble_scanning = false;
    esp_ble_gap_stop_ext_scan();
    printf("PG,%lu,findmy_count,distinct=%d\n", (unsigned long)peer_now_ms(),
           s_findmy_key_cnt);
  } else if (strncmp(cmd, "mac_rotate ", 11) == 0) {
    peer_ble_ensure();
    int n = atoi(cmd + 11);
    if (n < 3) n = 6;
    static const uint8_t p[7] = {0x02, 0x01, 0x06, 0x03, 0x09, 'M', 'G'};
    for (int i = 0; i < n; i++) {
      uint8_t rmac[6] = {0xC0, 0x47, 0x48, 0x54, (uint8_t)(i >> 8), (uint8_t)(i + 1)};
      peer_ble_ext_adv_send(p, sizeof(p), false, rmac);
      vTaskDelay(pdMS_TO_TICKS(150));
      esp_ble_gap_ext_adv_stop(1, &(uint8_t){0});
      vTaskDelay(pdMS_TO_TICKS(20));
    }
    printf("PG,%lu,mac_rotate,%d,ok\n", (unsigned long)peer_now_ms(), n);
  } else if (strncmp(cmd, "ble churn ", 10) == 0) {
    peer_ble_ensure();
    int n = atoi(cmd + 10);
    if (n < 15) n = 30;
    static const uint8_t p[7] = {0x02, 0x01, 0x06, 0x03, 0x09, 'S', 'P'};
    for (int i = 0; i < n; i++) {
      uint8_t rmac[6] = {0xC0, 0x53, 0x50, 0x59, (uint8_t)(i >> 8), (uint8_t)(i + 1)};
      peer_ble_ext_adv_send(p, sizeof(p), false, rmac);
      vTaskDelay(pdMS_TO_TICKS(180));
      esp_ble_gap_ext_adv_stop(1, &(uint8_t){0});
      vTaskDelay(pdMS_TO_TICKS(20));
    }
    printf("PG,%lu,ble_churn,%d,ok\n", (unsigned long)peer_now_ms(), n);
  } else if (strcmp(cmd, "ble off") == 0) {
    if (s_peer_bt_up) {
      esp_ble_gap_ext_adv_stop(1, &(uint8_t){0});
    }
    printf("PG,%lu,ble,0,off\n", (unsigned long)peer_now_ms());
#endif
  } else if (strncmp(cmd, "mod ", 4) == 0) {
    float hz = 0.0f;
    int depth = 0;
    if (sscanf(cmd + 4, "%f %d", &hz, &depth) >= 1) {
      s_mod_hz = hz;
      s_mod_depth = depth;
      s_mod_t0 = peer_now_ms();
      if (hz > 0.01f && depth > 0) {
        peer_stream_set(240);
      } else {
        peer_stream_set(0);
      }
      printf("PG,%lu,mod,%.2f,%d,ok\n", (unsigned long)peer_now_ms(), hz, depth);
    }
  } else if (strncmp(cmd, "gop ", 4) == 0) {
    int iv_ms = 1000, n = 10;
    if (sscanf(cmd + 4, "%d %d", &iv_ms, &n) >= 1) {
      ensure_wifi();
      esp_wifi_config_80211_tx_rate(WIFI_IF_AP, WIFI_PHY_RATE_6M);
      static uint8_t f[1300];
      memset(f, 0, sizeof(f));
      f[0] = 0x08;
      f[1] = 0x01; /* ToDS: a1=BSSID, a2=STA, a3=DA */
      static const uint8_t sta[6] = {0x02, 0x53, 0x50, 0x59, 0x00, 0x02};
      memcpy(f + 4, s_ap_bssid, 6);
      memcpy(f + 10, sta, 6);
      memcpy(f + 16, s_ap_bssid, 6);
      for (int i = 0; i < n; i++) {
        esp_wifi_80211_tx(WIFI_IF_AP, f, sizeof(f), true);
        if (i + 1 < n) vTaskDelay(pdMS_TO_TICKS(iv_ms));
      }
      printf("PG,%lu,gop,%d,%d,ok\n", (unsigned long)peer_now_ms(), iv_ms, n);
    }
  } else if (strncmp(cmd, "pmkid_m1 ", 9) == 0) {
    unsigned d[6];
    if (sscanf(cmd + 9, "%x:%x:%x:%x:%x:%x", &d[0], &d[1], &d[2], &d[3],
               &d[4], &d[5]) == 6) {
      ensure_wifi();
      /* 802.11 Data (0x08) FromDS (0x02) + LLC/SNAP (8B) + EAPOL-Key M1 (99B)
         with 22B RSN PMKID KDE (DD 14 00 0F AC 04 <16B PMKID>) */
      uint8_t f[24 + 8 + 99 + 22] = {0};
      f[0] = 0x08;
      f[1] = 0x02; /* FromDS: a1=DA(STA), a2=BSSID, a3=SA */
      for (int i = 0; i < 6; i++) f[4 + i] = (uint8_t)d[i];
      memcpy(f + 10, s_ap_bssid, 6);
      memcpy(f + 16, s_ap_bssid, 6);
      static const uint8_t snap[8] = {0xAA, 0xAA, 0x03, 0x00,
                                      0x00, 0x00, 0x88, 0x8E};
      memcpy(f + 24, snap, 8);
      uint8_t *e = f + 32;
      e[0] = 0x02; /* 802.1X-2004 */
      e[1] = 0x03; /* EAPOL-Key */
      e[2] = 0x00;
      e[3] = 95 + 22; /* body len */
      e[4] = 0x02;    /* RSN Key Descriptor */
      e[5] = 0x00;
      e[6] = 0x8A;    /* Key Info: ACK + Pairwise + v2 */
      e[8] = 16;      /* Key len */
      e[97] = 0x00;
      e[98] = 22;     /* Key Data Len */
      uint8_t *kd = e + 99;
      kd[0] = 0xDD;
      kd[1] = 0x14;
      kd[2] = 0x00;
      kd[3] = 0x0F;
      kd[4] = 0xAC;
      kd[5] = 0x04;
      for (int i = 0; i < 16; i++) kd[6 + i] = (uint8_t)(0xA0 + i);
      esp_wifi_80211_tx(WIFI_IF_AP, f, sizeof(f), false);
      printf("PG,%lu,pmkid_m1,1,ok\n", (unsigned long)peer_now_ms());
    }
  } else if (strcmp(cmd, "wps_m1") == 0) {
    ensure_wifi();
    esp_wifi_config_80211_tx_rate(WIFI_IF_AP, WIFI_PHY_RATE_6M);
    uint8_t f[24 + 8 + 13 + 48] = {0};
    f[0] = 0x08;
    f[1] = 0x02;
    static const uint8_t da[6] = {0x02, 0x53, 0x50, 0x59, 0x00, 0x01};
    memcpy(f + 4, da, 6);
    memcpy(f + 10, s_ap_bssid, 6);
    memcpy(f + 16, s_ap_bssid, 6);
    static const uint8_t snap[8] = {0xAA, 0xAA, 0x03, 0x00,
                                    0x00, 0x00, 0x88, 0x8E};
    memcpy(f + 24, snap, 8);
    uint8_t *e = f + 32;
    e[0] = 0x01;
    e[1] = 0x03;
    e[5] = 0x00;
    e[6] = 0x8A; /* ACK bit for wps_m1_identity */
    uint8_t *p = e + 13;
    static const char *dev = "SpyScanPeer";
    size_t dlen = strlen(dev);
    p[0] = 0x10; p[1] = 0x11; p[2] = 0x00; p[3] = (uint8_t)dlen;
    memcpy(p + 4, dev, dlen);
    p += 4 + dlen;
    uint16_t kd = (uint16_t)(p - (e + 13));
    e[11] = (uint8_t)(kd >> 8);
    e[12] = (uint8_t)(kd & 0xFF);
    esp_wifi_80211_tx(WIFI_IF_AP, f, (uint16_t)(p - f), false);
    printf("PG,%lu,wps_m1,1,ok\n", (unsigned long)peer_now_ms());
  } else if (strncmp(cmd, "flood ", 6) == 0) {
    ensure_wifi();
    int n = atoi(cmd + 6);
    if (n < 1) n = 20;
    if (n > 40) n = 40;
    uint8_t f[64] = {0};
    f[0] = 0x80; /* Beacon */
    memset(f + 4, 0xFF, 6);
    f[32] = 0x64;
    f[34] = 0x01;
    f[36] = 0x00;
    f[37] = 6;
    memcpy(f + 38, "SpyFld", 6);
    for (int i = 0; i < n; i++) {
      uint8_t mac[6] = {0x02, 0x53, 0x50, 0x59, 0x01, (uint8_t)(i + 1)};
      memcpy(f + 10, mac, 6);
      memcpy(f + 16, mac, 6);
      esp_wifi_80211_tx(WIFI_IF_AP, f, 44, false);
      vTaskDelay(pdMS_TO_TICKS(5));
    }
    printf("PG,%lu,flood,%d,ok\n", (unsigned long)peer_now_ms(), n);
  } else if (strncmp(cmd, "assert ", 7) == 0) {
    char tid[16] = {0}, cond[32] = {0};
    unsigned long to_ms = 3000;
    if (sscanf(cmd + 7, "%15s %31s %lu", tid, cond, &to_ms) >= 2) {
      if (strcmp(cond, "WAIT_DISCONNECT") == 0) {
        strncpy(s_assert_id, tid, sizeof(s_assert_id) - 1);
        s_assert_timeout_ms = (uint32_t)to_ms;
        s_assert_start_ms = peer_now_ms();
        s_wait_disconn = true;
        printf("PG,%lu,assert,1,%s=%s\n", (unsigned long)peer_now_ms(), tid,
               cond);
      }
    }
  } else if (strcmp(cmd, "opt test") == 0) {
    /* M01/M03/M05: 64x64 synthetic hexagonal bright retro-spot */
    uint8_t *buf = calloc(64 * 64, 1);
    if (buf) {
      for (int y = 24; y <= 40; y++) {
        int dy = abs(y - 32);
        int rx = 9 - dy / 2;
        for (int x = 32 - rx; x <= 32 + rx; x++) {
          buf[y * 64 + x] = 220;
        }
      }
      optical_blob_t b;
      for (int k = 0; k < 3; k++) {
        optical_analyse_diff(buf, 64, 64, 50.0f, &b);
      }
      optical_calibrate(400, 100.0f);
      float d_cm = optical_range_cm(100);
      printf("I,%lu,opt_m01,found=%d,area=%lu,circ=%.2f\n",
             (unsigned long)peer_now_ms(), b.blob_found ? 1 : 0,
             (unsigned long)b.area_px, b.circularity);
      printf("I,%lu,opt_m03,range_cm=%.1f\n", (unsigned long)peer_now_ms(),
             d_cm);
      printf("I,%lu,opt_m05,verts=%d,conf=%d\n", (unsigned long)peer_now_ms(),
             b.vertices, b.confidence);
      free(buf);
    }
  } else if (strcmp(cmd, "m02") == 0) {
    /* M02: NIR emitter bright spot detection */
    uint8_t *buf = calloc(64 * 64, 1);
    if (buf) {
      for (int y = 29; y <= 33; y++) {
        for (int x = 29; x <= 33; x++) {
          buf[y * 64 + x] = 240;
        }
      }
      uint32_t area = 0;
      int cx = 0, cy = 0;
      bool ok = optical_nir_detect(buf, 64, 64, 180, &area, &cx, &cy);
      printf("I,%lu,nir_m02,ok=%d,area=%lu,cx=%d,cy=%d\n",
             (unsigned long)peer_now_ms(), ok ? 1 : 0, (unsigned long)area, cx,
             cy);
      free(buf);
    }
  } else if (strcmp(cmd, "m06") == 0) {
    /* M06: 100 kHz LEDC strobe rolling-shutter check */
    float phase = 0.0f, err_cm = 0.0f;
    optical_rolling_shutter_measure(PIN_LED_AXIS, &phase, &err_cm);
    printf("I,%lu,m06_strobe,freq=100000,phase=%.1f,err_cm=%.1f\n",
           (unsigned long)peer_now_ms(), phase, err_cm);
  } else if (strcmp(cmd, "ir test") == 0) {
    /* M07: PWM 1000 Hz 50% duty classification */
    ir_probe_test_pwm(1000, 50);
  } else if (strcmp(cmd, "ir jam") == 0) {
    /* M08: LEDC 38 kHz on GPIO3, 80 ms pre-roll, capture within 80 ms */
    uint32_t base_a = 0, jam_a = 0;
    esp_err_t err = ir_jam_run(80, &base_a, &jam_a);
    int pct = (base_a > 0) ? (int)(((jam_a - base_a) * 100) / base_a) : 0;
    printf("I,%lu,ir_jam,err=%d,base=%lu,jam=%lu,growth_pct=%d\n",
           (unsigned long)peer_now_ms(), (int)err, (unsigned long)base_a,
           (unsigned long)jam_a, pct);
  } else if (strcmp(cmd, "report") == 0) {
    /* M51/M52: Populate sample telemetry and emit JSON + EXPORT bundle */
    ui_state_t ui;
    memset(&ui, 0, sizeof(ui));
    uart_rx_stats_t st = {0};
    uart_rx_parse_line("B,1000,6,aa:bb:cc:dd:ee:ff,4000,10,500,2,-48,S", &ui, peer_now_ms(), &st);
    uart_rx_parse_line("S,1100,433920,-42,-60,-40,12,80,3,OOK_BURST", &ui, peer_now_ms(), &st);
    uart_rx_parse_line("L,1,1,-55,120", &ui, peer_now_ms(), &st);
    ui.optical.lens_locked = true;
    ui.optical.range_cm = 120.0f;
    ui.optical.peak_val = 220;
    report_export_bundle(&ui, peer_now_ms());
  } else if (strcmp(cmd, "witness off") == 0) {
    s_witness_on = false;
    s_peer_ble_scanning = false;
    esp_ble_gap_stop_ext_scan();
    esp_wifi_set_promiscuous(false);
    printf("WIT,off,0\n");
  } else if (strcmp(cmd, "witness dump") == 0) {
    for (int k = 0; k < WIT_KIND_COUNT; k++) {
      printf("WIT,%s,%lu\n", s_wit_names[k], (unsigned long)wit_count_10s((wit_kind_t)k));
    }
  } else if (strncmp(cmd, "witness ", 8) == 0) {
    const char *wtype = cmd + 8;
    wit_kind_t wk = WIT_BEACON;
    for (int k = 0; k < WIT_KIND_COUNT; k++) {
      if (strcmp(wtype, s_wit_names[k]) == 0) { wk = (wit_kind_t)k; break; }
    }
    s_witness_kind = wk;
    s_witness_on = true;
    ensure_wifi();
    esp_wifi_set_promiscuous_rx_cb(peer_witness_promisc_cb);
    esp_wifi_set_promiscuous(true);
    peer_ble_ensure();
    s_peer_ble_scanning = true;
    static esp_ble_ext_scan_params_t wsp = {
        .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
        .filter_policy = BLE_SCAN_FILTER_ALLOW_ALL,
        .scan_duplicate = BLE_SCAN_DUPLICATE_DISABLE,
        .cfg_mask = ESP_BLE_GAP_EXT_SCAN_CFG_UNCODE_MASK,
        .uncoded_cfg = {.scan_type = BLE_SCAN_TYPE_PASSIVE,
                        .scan_interval = 0x50,
                        .scan_window = 0x30},
    };
    esp_ble_gap_set_ext_scan_params(&wsp);
    if (!s_wit_task) {
      xTaskCreate(peer_witness_task, "wit_task", 2048, NULL, 4, &s_wit_task);
    }
    printf("WIT,%s,%lu\n", s_wit_names[wk], (unsigned long)wit_count_10s(wk));
  } else if (strncmp(cmd, "spoof ", 6) == 0) {
    /* M22: Inject 4 beacons with backward sequence-number jumps to trigger SPOOF_SUSPECT */
    ensure_wifi();
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);
    uint8_t f[64] = {0};
    f[0] = 0x80; /* Beacon */
    memset(f + 4, 0xFF, 6);
    memcpy(f + 10, s_ap_bssid, 6);
    memcpy(f + 16, s_ap_bssid, 6);
    f[32] = 0x64;
    f[34] = 0x01;
    f[36] = 0x00; f[37] = 6; memcpy(f + 38, "SpySpf", 6);
    uint16_t seqs[4] = {400, 250, 100, 10};
    for (int i = 0; i < 4; i++) {
      uint16_t sc = (uint16_t)(seqs[i] << 4);
      f[22] = (uint8_t)(sc & 0xFF);
      f[23] = (uint8_t)(sc >> 8);
      esp_wifi_80211_tx(WIFI_IF_STA, f, 44, false);
      vTaskDelay(pdMS_TO_TICKS(15));
    }
    esp_wifi_set_mode(WIFI_MODE_APSTA);
    printf("PG,%lu,spoof,4,ok\n", (unsigned long)peer_now_ms());
  } else {
    printf("PG,%lu,unknown,0,%s\n", (unsigned long)peer_now_ms(), cmd);
  }
  return true;
}

#else
void peer_init(void) {}
bool peer_handle_command(const char *line) {
  (void)line;
  return false;
}
#endif
