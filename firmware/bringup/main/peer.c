#include "peer.h"
#include "sdkconfig.h"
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
#include "nvs_flash.h"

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
  esp_netif_create_default_wifi_ap();
  esp_netif_create_default_wifi_sta();

  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&cfg));
  ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                             &wifi_event_handler, NULL));
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
  ESP_ERROR_CHECK(esp_wifi_start());
  esp_wifi_set_ps(WIFI_PS_NONE);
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
static TaskHandle_t s_stream_task = NULL;

static void peer_stream_task(void *arg) {
  (void)arg;
  uint8_t frame[64] = {0};
  frame[0] = 0x08; /* Data */
  frame[1] = 0x02; /* FromDS */
  static const uint8_t da[6] = {0x02, 0x53, 0x50, 0x59, 0x00, 0x01};
  memcpy(frame + 4, da, 6); /* Unicast DA so 802.11g OFDM rate is used */
  for (;;) {
    if (s_stream_kbps > 0 && s_wifi_up) {
      memcpy(frame + 10, s_ap_bssid, 6);
      memcpy(frame + 16, s_ap_bssid, 6);
      esp_wifi_80211_tx(WIFI_IF_AP, frame, sizeof(frame), false);
      vTaskDelay(pdMS_TO_TICKS(10));
    } else {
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
      peer_ap_start("SpyScanFTM", "spy12345", false);
#ifdef CONFIG_ESP_WIFI_FTM_RESPONDER_SUPPORT
      /* Compensate for near-zero bench distance so raw RTT doesn't underflow */
      esp_wifi_ftm_resp_set_offset(30);
#endif
    }
    printf("PG,%lu,ftm_responder,%d,ok\n", (unsigned long)peer_now_ms(),
           on ? 1 : 0);
  } else if (strncmp(cmd, "stream ", 7) == 0) {
    peer_stream_set(atoi(cmd + 7));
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
