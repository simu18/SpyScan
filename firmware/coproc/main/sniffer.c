/*
 * SpyScan — Experiment E2 sniffer firmware (ESP32-S3, ESP-IDF 6.x)
 *
 * Purpose: measure per-device 802.11 traffic (bytes, frames, RSSI, direction)
 * in fixed time bins and stream it to a PC over USB Serial/JTAG.
 * Passive receive only: no frames are transmitted, payloads are not stored.
 *
 * Output lines (CSV, one record per line, '\n' terminated):
 *   I,<t_ms>,<key>,<value...>                         info / status
 *   A,<t_ms>,<ch>,<bssid>,<rssi>,<ssid>               access point (beacon),
 * once per BSSID
 *   B,<t_ms>,<ch>,<mac>,<tx_B>,<tx_n>,<rx_B>,<rx_n>,<rssi>,<role>,<bssid>
 *                                                     per-MAC activity in the
 * bin that ENDS at t_ms tx_* = data frames transmitted by <mac> (addr2)   ->
 * uplink for a client rx_* = unicast data frames addressed to <mac>      ->
 * downlink for a client role = S (sent ToDS frames => client/station), A (AP),
 * ? (unknown) RSSI is measured for frames transmitted by <mac>; 0 means no
 * sample. M,<t_ms>,<label>                                  marker echoed from
 * the PC (stimulus sync)
 *
 * Commands (send a line, '\n' terminated):
 *   ch <1..13>     lock to a channel (stops hopping)
 *   hop <ms>       hop channels 1..13 with the given dwell time
 *   bin <ms>       set bin length (20..5000 ms)
 *   mark <label>   echo a marker line with the device timestamp
 *   stat           print counters
 *   reset          clear the device table
 */
#include "ble_spam.h"
#include "camfingerprint.h"
#include "spyscan_offense.h"
#include "spyscan_out.h"
#include "subghz_ops.h"
#include "wifi_advanced.h"
#include "seqwatch.h"
#include "selftest.h"
#include "ble_enum.h"
#include "evil_twin.h"
#include "selfdetect.h"
#include "ftm_ranger.h"
#include "csi_vitals.h"
#include "findmy.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cc1101.h"
#include "sd_store.h"
#include "sx1278.h"
#include "driver/uart.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include <math.h>

#define PIN_COPROC_TX 43
#define PIN_COPROC_RX 44
#define COPROC_UART UART_NUM_1

#define MAX_DEV 64 /* tracked MACs; LRU replacement when full */
#define MAX_AP 32
#define PKT_QUEUE_LEN 1024

/* ------------------------------------------------------------------ */
/* Refcounted string side-table for SSID / WPS vendor strings.        */
#define STR_TAB_N 32
#define STR_TAB_NONE 0xFFFF
typedef struct {
  char buf[65];
  uint16_t refs;
} str_slot_t;
static str_slot_t s_str_tab[STR_TAB_N];
static portMUX_TYPE s_str_mux = portMUX_INITIALIZER_UNLOCKED;

static uint16_t str_tab_alloc(const char *s) {
  if (!s || !s[0]) return STR_TAB_NONE;
  uint16_t idx = STR_TAB_NONE;
  portENTER_CRITICAL(&s_str_mux);
  for (uint16_t i = 0; i < STR_TAB_N; i++) {
    if (s_str_tab[i].refs > 0 && strcmp(s_str_tab[i].buf, s) == 0) {
      s_str_tab[i].refs++;
      idx = i;
      break;
    }
  }
  if (idx == STR_TAB_NONE) {
    for (uint16_t i = 0; i < STR_TAB_N; i++) {
      if (s_str_tab[i].refs == 0) {
        strncpy(s_str_tab[i].buf, s, 64);
        s_str_tab[i].buf[64] = '\0';
        s_str_tab[i].refs = 1;
        idx = i;
        break;
      }
    }
  }
  portEXIT_CRITICAL(&s_str_mux);
  return idx;
}

static const char *str_tab_get(uint16_t idx) {
  if (idx >= STR_TAB_N) return "";
  return s_str_tab[idx].buf;
}

static void str_tab_unref(uint16_t idx) {
  if (idx >= STR_TAB_N) return;
  portENTER_CRITICAL(&s_str_mux);
  if (s_str_tab[idx].refs > 0) s_str_tab[idx].refs--;
  portEXIT_CRITICAL(&s_str_mux);
}

/* Compact record passed from the Wi-Fi callback to the aggregator.   */
typedef struct {
  uint32_t t_ms;
  uint16_t len;        /* sig_len, includes 4-byte FCS              */
  uint16_t ssid_idx;   /* index into s_str_tab, or STR_TAB_NONE     */
  uint16_t vendor_idx; /* index into s_str_tab, or STR_TAB_NONE     */
  uint8_t fc0, fc1;    /* frame control bytes                       */
  int8_t rssi;
  uint8_t ch;
  uint8_t a1[6], a2[6], a3[6];
} pkt_rec_t;

typedef struct {
  uint8_t mac[6];
  uint8_t bssid[6];
  uint8_t role; /* 'S', 'A', '?' */
  uint8_t ch;
  uint32_t tx_b, tx_n, rx_b, rx_n; /* current bin */
  uint32_t h[4];                   /* tx packet-size histogram (Method 1.3):
                                      [0]<100  [1]100-699  [2]700-1199  [3]>=1200 */
  int32_t rssi_sum;
  uint16_t rssi_n;
  uint32_t last_seen_ms;
  bool used;
} sta_t;

static QueueHandle_t s_pkt_q;
static sta_t s_dev[MAX_DEV];

static volatile uint32_t s_bin_ms = 100;
static volatile uint32_t s_hop_ms = 300; /* 0 = channel locked, 300 ms sweep by default */
static uint8_t s_focus[6]; /* per-packet capture target (Method 1.2) */
static volatile bool s_focus_on = false;
static volatile uint8_t s_channel = 1;
static volatile uint32_t s_drops = 0;
static volatile uint32_t s_rx_total = 0;
static volatile subghz_mode_t s_subghz_mode = SUBGHZ_MODE_MONITOR;

static inline uint32_t now_ms(void) {
  return (uint32_t)(esp_timer_get_time() / 1000);
}

/* ------------------------------------------------------------------ */
static bool s_promisc_on = false;
static bool s_if_started = false;
static volatile bool s_smoke_active = false;

static void set_promisc_tracked(bool en) {
  if (esp_wifi_set_promiscuous(en) == ESP_OK) s_promisc_on = en;
}

void sc_out(const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  if (n > 0) {
    int len = (n < (int)sizeof buf) ? n : (int)sizeof buf - 1;
    fwrite(buf, 1, len, stdout);
    uart_write_bytes(COPROC_UART, buf, len);
  }
}

void sc_tx_log(const char *cmd, int err) {
  if (err == 0) {
    sc_out("TXOK,%s\n", cmd ? cmd : "tx");
  } else {
    sc_out("TXERR,%s,%d\n", cmd ? cmd : "tx", err);
  }
}

#define MACFMT "%02x:%02x:%02x:%02x:%02x:%02x"
#define MACARG(m) (m)[0], (m)[1], (m)[2], (m)[3], (m)[4], (m)[5]

static inline bool is_unicast(const uint8_t *m) { return (m[0] & 0x01) == 0; }

/* ------------------------------------------------------------------ */
/* Method 2: Parse WPS Vendor-Specific IE (Tag 221 / 0xDD) in Probe/Assoc */
static void parse_wps_vendor(const uint8_t *h, uint16_t len, uint16_t offset,
                             char *out, size_t out_sz) {
  out[0] = 0;
  char dev_name[24] = {0};
  char model[24] = {0};
  char mfr[24] = {0};

  while (offset + 2 <= len) {
    uint8_t tag = h[offset];
    uint8_t tlen = h[offset + 1];
    if (offset + 2 + tlen > len)
      break;

    /* Tag 221 (0xDD) = Vendor Specific */
    if (tag == 0xdd && tlen >= 4) {
      /* Microsoft WPS OUI: 00:50:F2 with OUI Type 0x04 */
      if (h[offset + 2] == 0x00 && h[offset + 3] == 0x50 &&
          h[offset + 4] == 0xf2 && h[offset + 5] == 0x04) {
        uint16_t p = offset + 6;
        uint16_t end = offset + 2 + tlen;

        while (p + 4 <= end) {
          uint16_t attr_type = (h[p] << 8) | h[p + 1];
          uint16_t attr_len = (h[p + 2] << 8) | h[p + 3];
          p += 4;
          if (p + attr_len > end)
            break;

          if (attr_type == 0x1011 &&
              attr_len < sizeof dev_name) { /* Device Name */
            memcpy(dev_name, h + p, attr_len);
            dev_name[attr_len] = 0;
          } else if (attr_type == 0x1021 &&
                     attr_len < sizeof model) { /* Model Name */
            memcpy(model, h + p, attr_len);
            model[attr_len] = 0;
          } else if (attr_type == 0x1023 &&
                     attr_len < sizeof mfr) { /* Manufacturer */
            memcpy(mfr, h + p, attr_len);
            mfr[attr_len] = 0;
          }
          p += attr_len;
        }
      }
    }
    offset += 2 + tlen;
  }
  if (dev_name[0] || model[0] || mfr[0]) {
    snprintf(out, out_sz, "dev=%s,mod=%s,mfr=%s", dev_name[0] ? dev_name : "_",
             model[0] ? model : "_", mfr[0] ? mfr : "_");
    for (size_t i = 0; out[i]; ++i) {
      if (!isprint((unsigned char)out[i]) || out[i] == ',' || out[i] == ' ')
        out[i] = '_';
    }
  }
}

/* ------------------------------------------------------------------ */
static bool is_broadcast_disconnect(uint8_t fc0, const uint8_t *destination) {
  static const uint8_t broadcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
  return (fc0 == 0xc0 || fc0 == 0xa0) &&
         memcmp(destination, broadcast, sizeof broadcast) == 0;
}

/* Wi-Fi driver callback: runs in the Wi-Fi task. Keep it minimal.    */
static void IRAM_ATTR promisc_cb(void *buf, wifi_promiscuous_pkt_type_t type) {
  if (type != WIFI_PKT_DATA && type != WIFI_PKT_MGMT)
    return;
  static uint32_t s_probe_cache; /* unused guard, keeps decls local */
  (void)s_probe_cache;
  const wifi_promiscuous_pkt_t *p = (const wifi_promiscuous_pkt_t *)buf;
  const uint8_t *h = p->payload;
  uint16_t len = p->rx_ctrl.sig_len;
  if (len < 24)
    return;

  s_rx_total++;
  pkt_rec_t r;
  r.t_ms = now_ms();
  r.len = len;
  r.fc0 = h[0];
  r.fc1 = h[1];
  r.rssi = (int8_t)p->rx_ctrl.rssi;
  r.ch = (uint8_t)p->rx_ctrl.channel;
  memcpy(r.a1, h + 4, 6);
  memcpy(r.a2, h + 10, 6);
  memcpy(r.a3, h + 16, 6);
  r.ssid_idx = STR_TAB_NONE;
  r.vendor_idx = STR_TAB_NONE;

  if (type == WIFI_PKT_MGMT && h[0] == 0x80) {
    seq_check(h + 16, ((uint16_t)h[22] | ((uint16_t)h[23] << 8)) >> 4,
              now_ms());
    sd_beacon(h + 16, now_ms());
  }
  if (type == WIFI_PKT_MGMT && h[0] == 0x50) {
    hunt_frame(h, len, 0x50, now_ms());
  }
  if (type == WIFI_PKT_MGMT && h[0] == 0xB0 && len >= 30) {
    sae_note_auth(h + 16, h, len);
  }

  /* Beacon: type 0 (mgmt), subtype 8 -> fc0 == 0x80. SSID IE at offset 36. */
  if (type == WIFI_PKT_MGMT && h[0] == 0x80 && len > 38 && h[36] == 0) {
    uint8_t sl = h[37];
    if (sl > 32)
      sl = 32;
    char tmp_ssid[33];
    if (38 + sl <= len) {
      memcpy(tmp_ssid, h + 38, sl);
      tmp_ssid[sl] = 0;
      for (int i = 0; i < sl; ++i)
        if (!isprint((unsigned char)tmp_ssid[i]) || tmp_ssid[i] == ',')
          tmp_ssid[i] = '_';
      r.ssid_idx = str_tab_alloc(tmp_ssid);
      if (sl > 0)
        pmkid_cache_ssid((const uint8_t *)tmp_ssid, sl);
    }
  } else if (type == WIFI_PKT_MGMT &&
             (h[0] == 0x40 || h[0] == 0x00 || h[0] == 0x20)) {
    /* Probe Request (0x40), Assoc Request (0x00), Reassoc (0x20) */
    uint16_t offset = (h[0] == 0x40) ? 24 : 28;
    char tmp_vendor[65];
    tmp_vendor[0] = 0;
    parse_wps_vendor(h, len, offset, tmp_vendor, sizeof tmp_vendor);
    if (tmp_vendor[0])
      r.vendor_idx = str_tab_alloc(tmp_vendor);
    if (h[0] == 0x40)
      karma_probe(h, len, r.ch, r.t_ms);
    else
      hunt_frame(h, len, h[0], r.t_ms);
    /* cache the SSID so a PMKID line can carry it */
    if (h[0] == 0x00 && len > 30 && h[28] == 0x00 && h[29] <= 32)
      pmkid_cache_ssid(h + 30, h[29]);
  } else if (type == WIFI_PKT_MGMT && h[0] != 0xc0 && h[0] != 0xa0) {
    return; /* other management frames are not needed for E2 */
  }

  /* EAPOL-Key: LLC/SNAP 88 8e at the post-header offset (account for QoS 2B). */
  if (type == WIFI_PKT_DATA && (r.fc0 & 0x0f) == 0x08) {
    int off = 24 + (((r.fc1 & 0x03) == 0x03) ? 6 : 0) +
              ((r.fc0 & 0x80) ? 2 : 0);
    if ((int)len >= off + 8 + 4) {
      const uint8_t *llc = h + off;
      if (llc[0] == 0xaa && llc[1] == 0xaa && llc[3] == 0x00 &&
          llc[6] == 0x88 && llc[7] == 0x8e) {
        const uint8_t *eap = llc + 8;
        uint16_t elen = (uint16_t)(len - off - 8);
        const uint8_t *bssid = (r.fc1 & 0x01) ? r.a1 : r.a2;
        const uint8_t *sta = (r.fc1 & 0x01) ? r.a2 : r.a1;
        cap_note(bssid, sta, eap, elen);
        fp_note_eapol(sta, bssid, r.t_ms);
        uint16_t ki = ((uint16_t)eap[5] << 8) | eap[6];
        if (ki & 0x0080)
          wps_m1_identity(eap, elen, bssid, sta);
        pmkid_extract(bssid, sta, eap, elen);
      }
    }
  }

  if (xQueueSend(s_pkt_q, &r, 0) != pdTRUE) {
    s_drops++;
    str_tab_unref(r.ssid_idx);
    str_tab_unref(r.vendor_idx);
  }
}

/* ------------------------------------------------------------------ */
static sta_t *dev_get(const uint8_t *mac, uint32_t t) {
  sta_t *free_slot = NULL, *oldest = NULL;
  for (int i = 0; i < MAX_DEV; ++i) {
    sta_t *d = &s_dev[i];
    if (!d->used) {
      if (!free_slot)
        free_slot = d;
      continue;
    }
    if (memcmp(d->mac, mac, 6) == 0)
      return d;
    if (!oldest || d->last_seen_ms < oldest->last_seen_ms)
      oldest = d;
  }
  sta_t *d = free_slot ? free_slot : oldest; /* LRU replacement when full */
  memset(d, 0, sizeof *d);
  memcpy(d->mac, mac, 6);
  d->used = true;
  d->role = '?';
  d->last_seen_ms = t;
  return d;
}

typedef struct {
  uint8_t mac[6];
  uint32_t last_out_ms;
  int8_t last_rssi;
} ap_entry_t;
static ap_entry_t s_ap_entries[MAX_AP];
static int s_ap_entry_count = 0;

static void ap_seen(const pkt_rec_t *r) {
  int idx = -1;
  for (int i = 0; i < s_ap_entry_count; ++i) {
    if (memcmp(s_ap_entries[i].mac, r->a2, 6) == 0) {
      idx = i;
      break;
    }
  }
  if (idx < 0) {
    if (s_ap_entry_count < MAX_AP) {
      idx = s_ap_entry_count++;
      memcpy(s_ap_entries[idx].mac, r->a2, 6);
      s_ap_entries[idx].last_out_ms = 0;
      s_ap_entries[idx].last_rssi = r->rssi;
    } else {
      return;
    }
  }

  /* Emit on first discovery, on notable RSSI shift, or every 1200 ms */
  if (r->t_ms - s_ap_entries[idx].last_out_ms >= 1200 ||
      abs(r->rssi - s_ap_entries[idx].last_rssi) >= 3) {
    s_ap_entries[idx].last_out_ms = r->t_ms;
    s_ap_entries[idx].last_rssi = r->rssi;
    sc_out("A,%lu,%u," MACFMT ",%d,%s\n", (unsigned long)r->t_ms, r->ch,
        MACARG(r->a2), r->rssi, str_tab_get(r->ssid_idx));
  }
}

static void handle(const pkt_rec_t *r) {
  uint8_t type = (r->fc0 >> 2) & 0x3;
  if (type == 0) {        /* management frames */
    if (r->fc0 == 0x80) { /* beacon */
      ap_seen(r);
      sta_t *d = dev_get(r->a2, r->t_ms);
      d->role = 'A';
      memcpy(d->bssid, r->a2, 6);
      d->ch = r->ch;
      d->rssi_sum += r->rssi;
      d->rssi_n++;
      d->last_seen_ms = r->t_ms;
    } else if (r->vendor_idx != STR_TAB_NONE) { /* Probe/Assoc with WPS vendor info */
      sta_t *d = dev_get(r->a2, r->t_ms);
      d->role = 'S';
      d->ch = r->ch;
      d->rssi_sum += r->rssi;
      d->rssi_n++;
      d->last_seen_ms = r->t_ms;
      sc_out("V,%lu,%u," MACFMT ",%d,%s\n", (unsigned long)r->t_ms, r->ch,
          MACARG(r->a2), r->rssi, str_tab_get(r->vendor_idx));
    }
    return;
  }
  if (type != 2)
    return; /* data frames only */

  bool to_ds = r->fc1 & 0x01;
  bool from_ds = r->fc1 & 0x02;

  /* Transmitter = addr2 */
  sta_t *tx = dev_get(r->a2, r->t_ms);
  tx->tx_b += r->len;
  tx->tx_n++;
  tx->h[r->len < 100 ? 0 : r->len < 700 ? 1 : r->len < 1200 ? 2 : 3]++;
  tx->rssi_sum += r->rssi;
  tx->rssi_n++;
  tx->last_seen_ms = r->t_ms;
  tx->ch = r->ch;

  // fingering feed
  if (to_ds && !from_ds && r->len >= 600)
    fp_note_frame(r->a2, r->len, r->t_ms);

  /* Per-packet capture of one device for periodicity analysis (Method 1.2). */
  if (s_focus_on && memcmp(r->a2, s_focus, 6) == 0)
    sc_out("P,%lu,%u\n", (unsigned long)r->t_ms, r->len);
  if (to_ds && !from_ds) {
    tx->role = 'S';
    memcpy(tx->bssid, r->a1, 6);
  } else if (from_ds && !to_ds) {
    tx->role = 'A';
    memcpy(tx->bssid, r->a2, 6);
  }

  /* Receiver = addr1 (unicast only) */
  if (is_unicast(r->a1)) {
    sta_t *rx = dev_get(r->a1, r->t_ms);
    rx->rx_b += r->len;
    rx->rx_n++;
    rx->last_seen_ms = r->t_ms;
    rx->ch = r->ch;
    if (to_ds && !from_ds) {
      rx->role = 'A';
      memcpy(rx->bssid, r->a1, 6);
    } else if (from_ds && !to_ds) {
      if (rx->role == '?')
        rx->role = 'S';
      memcpy(rx->bssid, r->a2, 6);
    }
  }
}

static void flush_bin(uint32_t t_end) {
  for (int i = 0; i < MAX_DEV; ++i) {
    sta_t *d = &s_dev[i];
    if (!d->used || (d->tx_n == 0 && d->rx_n == 0))
      continue;
    int rssi = d->rssi_n ? (int)(d->rssi_sum / d->rssi_n) : 0;
    /* Fields 1..10 unchanged (back-compatible); 11..14 = tx size histogram. */
    sc_out("B,%lu,%u," MACFMT ",%lu,%lu,%lu,%lu,%d,%c," MACFMT
        ",%lu,%lu,%lu,%lu\n",
        (unsigned long)t_end, d->ch, MACARG(d->mac), (unsigned long)d->tx_b,
        (unsigned long)d->tx_n, (unsigned long)d->rx_b, (unsigned long)d->rx_n,
        rssi, d->role, MACARG(d->bssid), (unsigned long)d->h[0],
        (unsigned long)d->h[1], (unsigned long)d->h[2], (unsigned long)d->h[3]);
    d->tx_b = d->tx_n = d->rx_b = d->rx_n = 0;
    d->h[0] = d->h[1] = d->h[2] = d->h[3] = 0;
    d->rssi_sum = 0;
    d->rssi_n = 0;
  }
}

/* ------------------------------------------------------------------ */
static void agg_task(void *arg) {
  pkt_rec_t r;
  uint32_t next_bin = now_ms() + s_bin_ms;
  uint32_t next_hop = now_ms() + (s_hop_ms ? s_hop_ms : 1000);
  uint32_t next_stat = now_ms() + 5000;
  uint32_t next_fp = now_ms() + 250;
  uint32_t next_vitals = now_ms() + 5000;
  uint32_t next_sd = now_ms() + 500;
  uint32_t next_heartbeat = now_ms() + 1000;
  uint32_t next_tracker = now_ms() + 500;
  uint8_t hop_ch = 1;
  unsigned broadcast_disconnects = 0;

  for (;;) {
    int drained = 0;

    while (drained < 64 && xQueueReceive(s_pkt_q, &r, 0) == pdTRUE) {
      drained++;

      if (r.fc0 == 0xc0 || r.fc0 == 0xa0) {
        off_note_hostile(r.a2);

        if (is_broadcast_disconnect(r.fc0, r.a1))
          broadcast_disconnects++;

        str_tab_unref(r.ssid_idx);
        str_tab_unref(r.vendor_idx);
        continue;
      }

      handle(&r);
      str_tab_unref(r.ssid_idx);
      str_tab_unref(r.vendor_idx);
    }

    if (!drained && xQueueReceive(s_pkt_q, &r, pdMS_TO_TICKS(5)) == pdTRUE) {
      if (r.fc0 == 0xc0 || r.fc0 == 0xa0) {
        off_note_hostile(r.a2);
        if (is_broadcast_disconnect(r.fc0, r.a1))
          broadcast_disconnects++;
      } else {
        handle(&r);
      }
      str_tab_unref(r.ssid_idx);
      str_tab_unref(r.vendor_idx);
    }

    uint32_t t = now_ms();

    if ((int32_t)(t - next_bin) >= 0) {
      flush_bin(next_bin);
      next_bin += s_bin_ms;
      if ((int32_t)(t - next_bin) > 0)
        next_bin = t + s_bin_ms; /* fell behind */
    }
    off_holdoff_tick(t);
    if (s_hop_ms && !off_suppressed() && !s_smoke_active && (int32_t)(t - next_hop) >= 0) {
      if (off_state() == ATK_IDLE && !csi_armed()) {
        hop_ch = (hop_ch % 13) + 1;
        esp_wifi_set_channel(hop_ch, WIFI_SECOND_CHAN_NONE);
        s_channel = hop_ch;
      }
      next_hop = t + s_hop_ms;
    }
    if ((int32_t)(t - next_heartbeat) >= 0) {
      sc_out("H,%lu,COPROC_ALIVE\n", (unsigned long)t);
      next_heartbeat = t + 1000;
    }
    if ((int32_t)(t - next_tracker) >= 0) {
      /* Scan active tracked devices for strongest transmitter and threat
       * signature */
      int active_cnt = 0;
      int best_rssi = -100;
      int threat_type = 1; /* Default to Apple AirTag / FindMy */
      for (int i = 0; i < MAX_DEV; ++i) {
        sta_t *d = &s_dev[i];
        if (d->used && (t - d->last_seen_ms < 5000)) {
          active_cnt++;
          int r_avg = d->rssi_n ? (int)(d->rssi_sum / d->rssi_n) : -80;
          if (r_avg > best_rssi && r_avg < 0) {
            best_rssi = r_avg;
            /* Identify vendor signature if known */
            if (d->mac[0] == 0xa4 && d->mac[1] == 0xc1)
              threat_type = 3; /* Tuya */
            else if (d->mac[0] == 0x00 && d->mac[1] == 0x1a)
              threat_type = 2; /* Samsung */
            else
              threat_type = 1; /* Apple */
          }
        }
      }
      if (best_rssi > -100) {
        /* Estimate distance in cm: dist = 10^((-40 - rssi)/20) * 100 */
        double exp_val = (-40.0 - (double)best_rssi) / 20.0;
        int dist_cm = (int)(pow(10.0, exp_val) * 100.0);
        if (dist_cm < 10)
          dist_cm = 10;
        if (dist_cm > 999)
          dist_cm = 999;
        sc_out("L,%d,%d,%d,%d\n", active_cnt, threat_type, best_rssi, dist_cm);
      }
      next_tracker = t + 500;
    }
    if ((int32_t)(t - next_fp) >= 0) {
      fp_tick(t);
      next_fp = t + 250;
    }
    if ((int32_t)(t - next_vitals) >= 0) {
      vitals_analyse();
      next_vitals = t + 5000;
    }
    if ((int32_t)(t - next_sd) >= 0) {
      sd_decay(t);
      next_sd = t + 500;
    }
    if ((int32_t)(t - next_stat) >= 0) {
      sc_out("I,%lu,stat,rx=%lu,drops=%lu,ch=%u,bin=%lu,hop=%lu,heap=%lu\n",
          (unsigned long)t, (unsigned long)s_rx_total, (unsigned long)s_drops,
          s_channel, (unsigned long)s_bin_ms, (unsigned long)s_hop_ms,
          (unsigned long)esp_get_free_heap_size());
      sc_out("I,%lu,wifi_disconnects,broadcast=%u,threshold_exceeded=%u\n",
          (unsigned long)t, broadcast_disconnects,
          (unsigned)(broadcast_disconnects > 20));
      sc_out("I,%lu,hostile_score,%u\n", (unsigned long)t, sd_score());
      off_hostile_decay();
      broadcast_disconnects = 0;
      next_stat = t + 5000;
    }
  }
}

/* ------------------------------------------------------------------ */
static volatile bool s_spectrum_on = false;

static void emit_sx1278_spectrum(void) {
  int8_t bins[20];
  int peak_rssi = -127;
  uint32_t peak_freq = 433000000;
  int n = sx1278_sweep_bins(433000000, 100000, 20, bins, &peak_rssi, &peak_freq);
  if (n <= 0) return;
  sc_out("W,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d\n",
         bins[0], bins[1], bins[2], bins[3], bins[4],
         bins[5], bins[6], bins[7], bins[8], bins[9],
         bins[10], bins[11], bins[12], bins[13], bins[14],
         bins[15], bins[16], bins[17], bins[18], bins[19]);
  uint32_t t = now_ms();
  sc_out("S,%lu,%lu,%d,%d,%d,0,0,0,CLEAR\n", (unsigned long)t,
         (unsigned long)(peak_freq / 1000), peak_rssi, peak_rssi, peak_rssi);
}

/* Sub-1 GHz RF Bug Hunter Task (SX1278 / Sub-GHz)                    */
static void subghz_task(void *arg) {
  subghz_sample_t sample;
  uint32_t last_emit = 0;
  uint8_t sweep_ch = 0;

  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(20)); /* 50 Hz sampling rate */

    if (!cc1101_is_connected()) {
      if (s_spectrum_on && sx1278_present()) {
        emit_sx1278_spectrum();
        vTaskDelay(pdMS_TO_TICKS(50));
      } else {
        vTaskDelay(pdMS_TO_TICKS(250));
      }
      continue;
    }

    if (s_subghz_mode == SUBGHZ_MODE_OFF) {
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }

    if (s_subghz_mode == SUBGHZ_MODE_SWEEP) {
      sweep_ch = (sweep_ch + 1) % 10;
      cc1101_set_channel(sweep_ch);
    }

    cc1101_process_step(&sample);

    uint32_t t = now_ms();
    /* Emit Sub-1 GHz telemetry every 100 ms or immediately on threat */
    if (t - last_emit >= 100 || sample.threat == THREAT_ANALOG_BUG) {
      last_emit = t;
      sc_out("S,%lu,%lu,%d,%d,%d,%u,%u,%d,%s\n", (unsigned long)t,
          (unsigned long)sample.freq_khz, (int)sample.rssi_instant,
          (int)sample.rssi_mean, (int)sample.rssi_peak,
          (unsigned)(sample.variance * 10.0f), (unsigned)sample.duty_percent,
          (int)sample.threat, sample.threat_name);
    }
    subghz_compass_feed(sample.rssi_instant, t);
  }
}

/* ------------------------------------------------------------------ */
static void cmd_task(void *arg) {
  static size_t s_subghz_recorded_syms = 0;
  char line_buf[96];
  char uline_buf[96];
  int n = 0, un = 0;
  uint8_t c;
  for (;;) {
    char *line = NULL;
    int input = getchar();
    if (input != EOF) {
      c = (uint8_t)input;
      if (c == '\r') {
        /* ignore */
      } else if (c != '\n' && n < (int)sizeof line_buf - 1) {
        line_buf[n++] = (char)c;
      } else {
        line_buf[n] = 0;
        n = 0;
        line = line_buf;
      }
    }
    if (!line) {
      uint8_t ub = 0;
      if (uart_read_bytes(COPROC_UART, &ub, 1, 0) == 1) {
        if (ub == '\r') {
          /* ignore */
        } else if (ub != '\n' && un < (int)sizeof uline_buf - 1) {
          uline_buf[un++] = (char)ub;
        } else {
          uline_buf[un] = 0;
          un = 0;
          line = uline_buf;
        }
      }
    }
    if (!line) {
      vTaskDelay(1);
      continue;
    }

    uint32_t t = now_ms();
    if (strcmp(line, "tx state") == 0) {
      wifi_mode_t wmode = WIFI_MODE_NULL;
      esp_wifi_get_mode(&wmode);
      uint8_t cur_ch = 0;
      wifi_second_chan_t sec = WIFI_SECOND_CHAN_NONE;
      esp_err_t che = esp_wifi_get_channel(&cur_ch, &sec);
      wifi_ap_record_t ap = {0};
      int sta_conn = (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) ? 1 : 0;
      sc_out("STATE,mode=%d,promisc=%d,ch=%u,ch_err=%d,if_started=%d,sta_connected=%d\n",
             (int)wmode, s_promisc_on ? 1 : 0, (unsigned)cur_ch, (int)che,
             s_if_started ? 1 : 0, sta_conn);
    } else if (strncmp(line, "tx smoke ", 9) == 0) {
      int ch = 6, cnt = 200;
      sscanf(line + 9, "%d %d", &ch, &cnt);
      if (ch < 1 || ch > 13) ch = 6;
      if (cnt < 1) cnt = 1;
      if (cnt > 1000) cnt = 1000;
      s_smoke_active = true;
      off_hop_hold(true);
      esp_wifi_set_max_tx_power(84);
      esp_wifi_set_channel((uint8_t)ch, WIFI_SECOND_CHAN_NONE);
      set_promisc_tracked(true);
      uint8_t f[96];
      memset(f, 0, sizeof(f));
      uint8_t *p = f;
      *p++ = 0x80; *p++ = 0x00; *p++ = 0x00; *p++ = 0x00;
      memset(p, 0xFF, 6); p += 6;
      static const uint8_t bssid[6] = {0x02, 0x53, 0x4D, 0x4B, 0x00, 0x01};
      memcpy(p, bssid, 6); p += 6;
      memcpy(p, bssid, 6); p += 6;
      *p++ = 0x00; *p++ = 0x00;
      uint64_t ts = (uint64_t)esp_timer_get_time();
      memcpy(p, &ts, 8); p += 8; /* timestamp */
      *p++ = 0x64; *p++ = 0x00; /* beacon interval 100 TU */
      *p++ = 0x01; *p++ = 0x04; /* ESS + short slot */
      static const char ssid[] = "SPYSCAN-SMOKE";
      *p++ = 0x00; *p++ = (uint8_t)(sizeof(ssid) - 1);
      memcpy(p, ssid, sizeof(ssid) - 1); p += sizeof(ssid) - 1;
      *p++ = 0x01; *p++ = 0x04; *p++ = 0x82; *p++ = 0x84; *p++ = 0x8B; *p++ = 0x96;
      *p++ = 0x03; *p++ = 0x01; *p++ = (uint8_t)ch;
      uint16_t flen = (uint16_t)(p - f); /* hardware appends 4-byte FCS */
      for (int i = 0; i < cnt; i++) {
        esp_err_t e = esp_wifi_80211_tx(WIFI_IF_STA, f, flen, true);
        sc_out("SMOKE,len=%u,ret=%d\n", (unsigned)flen, (int)e);
        vTaskDelay(pdMS_TO_TICKS(4));
      }
      off_hop_hold(false);
      s_smoke_active = false;
    } else if (strncmp(line, "ch ", 3) == 0) {
      int ch = atoi(line + 3);
      if (ch >= 1 && ch <= 13) {
        s_hop_ms = 0;
        s_channel = (uint8_t)ch;
        esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
        sc_out("I,%lu,channel,%d\n", (unsigned long)t, ch);
      }
    } else if (strncmp(line, "hop ", 4) == 0) {
      int ms = atoi(line + 4);
      s_hop_ms = (ms >= 50) ? (uint32_t)ms : 0;
      sc_out("I,%lu,hop,%lu\n", (unsigned long)t, (unsigned long)s_hop_ms);
    } else if (strncmp(line, "bin ", 4) == 0) {
      int ms = atoi(line + 4);
      if (ms >= 20 && ms <= 5000)
        s_bin_ms = (uint32_t)ms;
      sc_out("I,%lu,bin,%lu\n", (unsigned long)t, (unsigned long)s_bin_ms);
    } else if (strncmp(line, "focus ", 6) == 0) {
      unsigned m[6];
      if (strncmp(line + 6, "off", 3) == 0) {
        s_focus_on = false;
        sc_out("I,%lu,focus,off\n", (unsigned long)t);
      } else if (sscanf(line + 6, "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2],
                        &m[3], &m[4], &m[5]) == 6) {
        for (int i = 0; i < 6; ++i)
          s_focus[i] = (uint8_t)m[i];
        s_focus_on = true;
        sc_out("I,%lu,focus," MACFMT "\n", (unsigned long)t, MACARG(s_focus));
      }
    } else if (strncmp(line, "subghz ", 7) == 0) {
      char *subcmd = line + 7;
      if (strcmp(subcmd, "433") == 0) {
        cc1101_set_channel(0);
        cc1101_set_frequency(433920000);
        s_subghz_mode = SUBGHZ_MODE_MONITOR;
        cc1101_set_mode(SUBGHZ_MODE_MONITOR);
        sc_out("I,%lu,subghz,freq=433.92MHz\n", (unsigned long)t);
      } else if (strcmp(subcmd, "868") == 0) {
        cc1101_set_channel(0);
        cc1101_set_frequency(868300000);
        s_subghz_mode = SUBGHZ_MODE_MONITOR;
        cc1101_set_mode(SUBGHZ_MODE_MONITOR);
        sc_out("I,%lu,subghz,freq=868.30MHz\n", (unsigned long)t);
      } else if (strcmp(subcmd, "315") == 0) {
        cc1101_set_channel(0);
        cc1101_set_frequency(315000000);
        s_subghz_mode = SUBGHZ_MODE_MONITOR;
        cc1101_set_mode(SUBGHZ_MODE_MONITOR);
        sc_out("I,%lu,subghz,freq=315.00MHz\n", (unsigned long)t);
      } else if (strcmp(subcmd, "sweep") == 0) {
        s_subghz_mode = SUBGHZ_MODE_SWEEP;
        cc1101_set_mode(SUBGHZ_MODE_SWEEP);
        sc_out("I,%lu,subghz,mode=SWEEP_433MHz\n", (unsigned long)t);
      } else if (strcmp(subcmd, "off") == 0) {
        s_subghz_mode = SUBGHZ_MODE_OFF;
        cc1101_set_mode(SUBGHZ_MODE_OFF);
        sc_out("I,%lu,subghz,mode=OFF\n", (unsigned long)t);
      } else if (strcmp(subcmd, "init") == 0) {
        bool ok = cc1101_init();
        sc_out("I,%lu,subghz_init,%s,ver=0x%02x\n", (unsigned long)t,
            ok ? "OK" : "FAIL", cc1101_read_version());
      } else if (strcmp(subcmd, "decode") == 0) {
        uint32_t code = 0;
        if (!subghz_decode_last(s_subghz_recorded_syms, &code)) {
          sc_out("G,%lu,%lu,0,decode_none\n", (unsigned long)t, cc1101_freq_khz());
        }
      } else if (strcmp(subcmd, "inject_ev1527") == 0) {
        s_subghz_recorded_syms = subghz_inject_ev1527(0xA55A0Fu);
        sc_out("G,%lu,%lu,%u,inject\n", (unsigned long)t, cc1101_freq_khz(),
               (unsigned)s_subghz_recorded_syms);
      } else if (strcmp(subcmd, "loopback") == 0) {
        size_t n_sym = subghz_loopback();
        s_subghz_recorded_syms = n_sym;
        sc_out("SE,M31,%s,%s\n", n_sym >= 24 ? "PASS" : "FAIL",
               n_sym >= 24 ? "symbols_match" : "no_jumper");
      } else if (strncmp(subcmd, "rec", 3) == 0) {
        s_subghz_recorded_syms = subghz_record((uint32_t)atoi(subcmd + 4));
        sc_out("G,%lu,%lu,%u,rec\n", (unsigned long)t, cc1101_freq_khz(),
               (unsigned)s_subghz_recorded_syms);
      } else if (strncmp(subcmd, "play", 4) == 0) {
        int reps = atoi(subcmd + 5);
        if (reps <= 0)
          reps = 3;
        esp_err_t e = subghz_replay(s_subghz_recorded_syms, (uint8_t)reps);
        sc_out("G,%lu,%lu,%u,play,%s\n", (unsigned long)t, cc1101_freq_khz(),
               (unsigned)s_subghz_recorded_syms, e == ESP_OK ? "ok" : "fail");
      } else if (strncmp(subcmd, "jam ", 4) == 0) {
        subghz_jam(strncmp(subcmd + 4, "on", 2) == 0);
      } else {
        sc_out("I,%lu,subghz_unknown,%s\n", (unsigned long)t, subcmd);
      }
    } else if (strncmp(line, "atk ", 4) == 0) {
      if (strncmp(line + 4, "stop", 4) == 0) {
        off_stop();
      } else if (strncmp(line + 4, "beacon ", 7) == 0) {
        int n = atoi(line + 11);
        off_beacon((uint16_t)(n > 0 ? n : 40));
      } else if (strncmp(line + 4, "deauth ", 7) == 0) {
        unsigned b[6], s2[6];
        char who[24];
        int cnt = 8, rs = 0x07;
        int got = sscanf(line + 11, "%x:%x:%x:%x:%x:%x %23s %d %d", &b[0],
                         &b[1], &b[2], &b[3], &b[4], &b[5], who, &cnt, &rs);
        if (got >= 7) {
          uint8_t bb[6], ss[6];
          for (int i = 0; i < 6; i++)
            bb[i] = (uint8_t)b[i];
          if (strcmp(who, "all") == 0) {
            off_kick(bb, NULL, (uint16_t)cnt, (uint8_t)rs);
          } else if (sscanf(who, "%x:%x:%x:%x:%x:%x", &s2[0], &s2[1], &s2[2],
                            &s2[3], &s2[4], &s2[5]) == 6) {
            for (int i = 0; i < 6; i++)
              ss[i] = (uint8_t)s2[i];
            off_kick(bb, ss, (uint16_t)cnt, (uint8_t)rs);
          }
        } else {
          sc_out("I,%lu,atk_badargs\n", (unsigned long)t);
        }
      }
    } else if (strncmp(line, "cap ", 4) == 0) {
      if (strncmp(line + 4, "start", 5) == 0) {
        esp_wifi_set_promiscuous(true);
        cap_start();
      } else
        cap_stop();
    } else if (strncmp(line, "csi ", 4) == 0) {
      sc_out("I,%lu,csi_cmd,%s\n", (unsigned long)t,
             csi_arm(strncmp(line + 4, "on", 2) == 0) == ESP_OK ? "ok"
                                                                : "fail");
    } else if (strncmp(line, "ble ", 4) == 0) {
      if (strncmp(line + 4, "off", 3) == 0) {
        ble_down();
        sc_out("I,%lu,ble,off\n", (unsigned long)t);
      } else if (strcmp(line + 4, "scan on") == 0) {
        ble_scan_enable(true);
      } else if (strcmp(line + 4, "scan off") == 0) {
        ble_scan_enable(false);
      } else if (strncmp(line + 4, "enum ", 5) == 0) {
        unsigned b[6];
        if (sscanf(line + 9, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3],
                   &b[4], &b[5]) == 6) {
          uint8_t bb[6];
          for (int i = 0; i < 6; i++) bb[i] = (uint8_t)b[i];
          ble_enum_start(bb);
        }
      } else {
        uint16_t r = (uint16_t)atoi(line + 4);
        ble_flood(r ? r : 4);
      }
    } else if (strncmp(line, "compass ", 8) == 0) {
      subghz_compass_enable(strncmp(line + 8, "on", 2) == 0);
    } else if (strncmp(line, "fp probe ", 9) == 0) {
      unsigned b[6], s2[6];
      if (sscanf(line + 9, "%x:%x:%x:%x:%x:%x %x:%x:%x:%x:%x:%x", &b[0], &b[1],
                 &b[2], &b[3], &b[4], &b[5], &s2[0], &s2[1], &s2[2], &s2[3],
                 &s2[4], &s2[5]) == 12) {
        uint8_t bb[6], ss[6];
        for (int i = 0; i < 6; i++) {
          bb[i] = (uint8_t)b[i];
          ss[i] = (uint8_t)s2[i];
        }
        fp_probe(bb, ss, s_channel);
      }
    } else if (strncmp(line, "karma ", 6) == 0) {
      karma_on(strncmp(line + 6, "on", 2) == 0);
      sc_out("I,%lu,karma,%s\n", (unsigned long)t, s_karma ? "on" : "off");
    } else if (strncmp(line, "hunt ", 5) == 0) {
      bool on = (strncmp(line + 5, "on", 2) == 0);
      if (on) esp_wifi_set_promiscuous(true);
      hunt_on(on);
    } else if (strncmp(line, "csa ", 4) == 0) {
      unsigned b[6];
      int ch = 0, cnt = 12;
      if (sscanf(line + 4, "%x:%x:%x:%x:%x:%x %d %d", &b[0], &b[1], &b[2],
                 &b[3], &b[4], &b[5], &ch, &cnt) >= 7) {
        uint8_t bb[6];
        for (int i = 0; i < 6; i++)
          bb[i] = (uint8_t)b[i];
        csa_herd(bb, (uint8_t)ch, (uint8_t)cnt);
      }
    } else if (strncmp(line, "party", 5) == 0) {
      int r = atoi(line + 5);
      off_party((uint16_t)(r > 0 ? r : 1));
    } else if (strncmp(line, "steg ", 5) == 0) {
      off_steg_ssid(line + 5, 3);
    } else if (strcmp(line, "tagstorm off") == 0) {
      findmy_stop();
      sc_out("I,%lu,tagstorm,stopped\n", (unsigned long)t);
    } else if (strncmp(line, "tagstorm", 8) == 0) {
      int cyc = atoi(line + 8);
      findmy_tagstorm((uint16_t)(cyc > 0 ? cyc : 150));
    } else if (strcmp(line, "holdoff off") == 0) {
      off_holdoff_stop();
    } else if (strncmp(line, "holdoff ", 8) == 0) {
      unsigned b[6];
      if (sscanf(line + 8, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3],
                 &b[4], &b[5]) == 6) {
        uint8_t bb[6];
        for (int i = 0; i < 6; i++) bb[i] = (uint8_t)b[i];
        off_holdoff_start(bb);
      }
    } else if (strcmp(line, "roomkill on") == 0) {
      subghz_jam(true);
      uint8_t rk_bssid[6] = {0x02, 0x53, 0x50, 0x59, 0x00, 0x01};
      int best_rssi = -127;
      for (int i = 0; i < MAX_DEV; i++) {
        if (s_dev[i].used && is_unicast(s_dev[i].bssid) &&
            memcmp(s_dev[i].bssid, "\0\0\0\0\0\0", 6) != 0) {
          int r = s_dev[i].rssi_n ? (int)(s_dev[i].rssi_sum / s_dev[i].rssi_n) : -90;
          if (r > best_rssi) {
            best_rssi = r;
            memcpy(rk_bssid, s_dev[i].bssid, 6);
          }
        }
      }
      off_holdoff_start(rk_bssid);
      sc_out("I,%lu,roomkill,on,jam=1,sustained=400ms\n", (unsigned long)t);
    } else if (strcmp(line, "roomkill off") == 0) {
      subghz_jam(false);
      off_stop();
      sc_out("I,%lu,roomkill,off\n", (unsigned long)t);
    } else if (strcmp(line, "xray") == 0) {
      int ch_cnt[14] = {0};
      int total = 0;
      for (int i = 0; i < MAX_DEV; ++i) {
        if (s_dev[i].used && (t - s_dev[i].last_seen_ms < 15000)) {
          total++;
          if (s_dev[i].ch >= 1 && s_dev[i].ch <= 13) ch_cnt[s_dev[i].ch]++;
        }
      }
      sc_out("I,%lu,xray,dev=%d,ch1=%d,ch6=%d,ch11=%d\n", (unsigned long)t,
             total, ch_cnt[1], ch_cnt[6], ch_cnt[11]);
    } else if (strcmp(line, "macghost") == 0) {
      int total = 0, best = -127;
      for (int i = 0; i < MAX_DEV; ++i) {
        if (s_dev[i].used && (t - s_dev[i].last_seen_ms < 15000)) {
          total++;
          int r = s_dev[i].rssi_n ? (int)(s_dev[i].rssi_sum / s_dev[i].rssi_n) : -80;
          if (r > best && r < 0) best = r;
        }
      }
      sc_out("I,%lu,macghost,tracked=%d,best_rssi=%d\n", (unsigned long)t,
             total, best);
    } else if (strcmp(line, "evidence") == 0) {
      sd_store_write_bundle("{\"mode\":\"EVIDENCE_60\"}");
    } else if (strncmp(line, "sd log ", 7) == 0) {
      sd_store_append("LOG", line + 7);
      sc_out("I,%lu,sd_log,seq=%lu\n", (unsigned long)t,
             (unsigned long)sd_store_seq());
    } else if (strcmp(line, "spectrum on") == 0) {
      s_spectrum_on = true;
      sc_out("I,%lu,spectrum,on\n", (unsigned long)t);
    } else if (strcmp(line, "spectrum off") == 0) {
      s_spectrum_on = false;
      sc_out("I,%lu,spectrum,off\n", (unsigned long)t);
    } else if (strcmp(line, "sx1278 sweep") == 0) {
      emit_sx1278_spectrum();
      int peak_rssi = -127;
      uint32_t peak_freq = 0;
      int n = sx1278_sweep(433000000, 100000, 20, &peak_rssi, &peak_freq);
      sc_out("I,%lu,sx1278_sweep,steps=%d,peak_khz=%lu,rssi=%d\n",
             (unsigned long)t, n, (unsigned long)(peak_freq / 1000), peak_rssi);
    } else if (strncmp(line, "txpower ", 8) == 0) {
      int p = atoi(line + 8);
      if (p >= 8 && p <= 84)
        esp_wifi_set_max_tx_power((int8_t)p);
      sc_out("I,%lu,txpower,%d\n", (unsigned long)t, p);
    } else if (strncmp(line, "ftm ", 4) == 0) {
      unsigned b[6];
      int ch = 0;
      if (sscanf(line + 4, "%x:%x:%x:%x:%x:%x %d", &b[0], &b[1], &b[2], &b[3],
                 &b[4], &b[5], &ch) == 7) {
        uint8_t bb[6];
        for (int i = 0; i < 6; i++)
          bb[i] = (uint8_t)b[i];
        sc_out("I,%lu,ftm,%s\n", (unsigned long)t,
               ftm_range(bb, (uint8_t)ch) == ESP_OK ? "started" : "busy");
      }
    } else if (strncmp(line, "pmkid ", 6) == 0) {
      unsigned b[6];
      if (sscanf(line + 6, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3],
                 &b[4], &b[5]) == 6) {
        uint8_t bb[6];
        for (int i = 0; i < 6; i++)
          bb[i] = (uint8_t)b[i];
        sc_out("I,%lu,pmkid,%s\n", (unsigned long)t,
               pmkid_probe(bb, s_channel) == ESP_OK ? "sent" : "no_ssid");
      }
    } else if (strncmp(line, "sae ", 4) == 0) {
      unsigned b[6];
      int cnt = 20;
      if (sscanf(line + 4, "%x:%x:%x:%x:%x:%x %d", &b[0], &b[1], &b[2], &b[3],
                 &b[4], &b[5], &cnt) >= 6) {
        uint8_t bb[6];
        for (int i = 0; i < 6; i++)
          bb[i] = (uint8_t)b[i];
        sae_flood(bb, s_channel, (uint16_t)cnt);
      }
    } else if (strncmp(line, "vitals ", 7) == 0) {
      bool on = (strncmp(line + 7, "on", 2) == 0);
      vitals_on(on);
      csi_arm(on);
      sc_out("I,%lu,vitals,%s\n", (unsigned long)t, on ? "on" : "off");
    } else if (strncmp(line, "findmy ", 7) == 0) {
      if (strncmp(line + 7, "off", 3) == 0)
        findmy_stop();
      else
        findmy_broadcast((uint8_t)atoi(line + 7));
    } else if (strncmp(line, "seqwatch ", 9) == 0) {
      bool on = (strncmp(line + 9, "on", 2) == 0);
      seq_enable(on);
      sc_out("I,%lu,seqwatch,%s\n", (unsigned long)t, on ? "on" : "off");
    } else if (strncmp(line, "evil ", 5) == 0) {
      if (strncmp(line + 5, "start", 5) == 0) {
        evil_twin_start(line[10] == ' ' ? line + 11 : "Free_WiFi_Portal");
      } else {
        evil_twin_stop();
      }
    } else if (strncmp(line, "testap start ", 13) == 0) {
      char ssid[33] = {0}, psk[65] = {0};
      int hidden = 0;
      if (sscanf(line + 13, "%32s %64s %d", ssid, psk, &hidden) >= 2) {
        s_hop_ms = 0;
        s_channel = 1;
        /* Disable promiscuous BEFORE switching to APSTA — promiscuous
           mode suppresses AP beacon TX on ESP32-S3. */
        esp_wifi_set_promiscuous(false);
        esp_wifi_set_mode(WIFI_MODE_APSTA);
        wifi_config_t ap = {0};
        strncpy((char *)ap.ap.ssid, ssid, sizeof(ap.ap.ssid) - 1);
        ap.ap.ssid_len = (uint8_t)strlen(ssid);
        strncpy((char *)ap.ap.password, psk, sizeof(ap.ap.password) - 1);
        ap.ap.channel = 1;
        ap.ap.beacon_interval = 100;
        ap.ap.max_connection = 4;
        ap.ap.ssid_hidden = hidden ? 1 : 0;
        ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
        ap.ap.pmf_cfg.capable = false;
        ap.ap.pmf_cfg.required = false;
        esp_wifi_set_config(WIFI_IF_AP, &ap);
        esp_wifi_set_channel(1, WIFI_SECOND_CHAN_NONE);
        /* Let the AP interface start beaconing before we report ready */
        vTaskDelay(pdMS_TO_TICKS(500));
        uint8_t mac[6] = {0};
        esp_wifi_get_mac(WIFI_IF_AP, mac);
        sc_out("I,%lu,testap,on,ssid=%s,bssid=%02x:%02x:%02x:%02x:%02x:%02x,hidden=%d\n",
               (unsigned long)t, ssid, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
               hidden ? 1 : 0);
      }
    } else if (strcmp(line, "testap stop") == 0) {
      esp_wifi_set_mode(WIFI_MODE_STA);
      esp_wifi_set_promiscuous(true);
      esp_wifi_set_channel(s_channel, WIFI_SECOND_CHAN_NONE);
      sc_out("I,%lu,testap,off\n", (unsigned long)t);
    } else if (strncmp(line, "teststa connect ", 16) == 0) {
      char ssid[33] = {0}, psk[65] = {0};
      if (sscanf(line + 16, "%32s %64s", ssid, psk) >= 1) {
        s_hop_ms = 0;
        wifi_config_t sc = {0};
        strncpy((char *)sc.sta.ssid, ssid, sizeof(sc.sta.ssid) - 1);
        strncpy((char *)sc.sta.password, psk, sizeof(sc.sta.password) - 1);
        esp_wifi_disconnect();
        esp_wifi_set_mode(WIFI_MODE_STA);
        esp_wifi_set_config(WIFI_IF_STA, &sc);
        esp_wifi_set_promiscuous(true);
        esp_wifi_connect();
        sc_out("I,%lu,teststa,connecting,%s\n", (unsigned long)t, ssid);
      }
    } else if (strcmp(line, "teststa stop") == 0) {
      esp_wifi_disconnect();
      esp_wifi_set_promiscuous(true);
      sc_out("I,%lu,teststa,off\n", (unsigned long)t);
    } else if (strcmp(line, "selftest") == 0) {
      selftest_run();
    } else if (strncmp(line, "mark ", 5) == 0) {
      sc_out("M,%lu,%s\n", (unsigned long)t, line + 5);
    } else if (strcmp(line, "stat") == 0) {
      sc_out("I,%lu,stat,rx=%lu,drops=%lu,ch=%u\n", (unsigned long)t,
          (unsigned long)s_rx_total, (unsigned long)s_drops, s_channel);
    } else if (strcmp(line, "reset") == 0) {
      memset(s_dev, 0, sizeof s_dev);
      s_ap_entry_count = 0;
      sc_out("I,%lu,reset\n", (unsigned long)t);
    } else if (line[0]) {
      sc_out("I,%lu,unknown_cmd,%s\n", (unsigned long)t, line);
    }
  }
}

/* ------------------------------------------------------------------ */
void app_main(void) {
  esp_log_level_set("*", ESP_LOG_WARN);

  /* Use the interrupt-driven USB Serial/JTAG driver instead of the default
     polling console: buffered TX (bursts of B lines do not stall the
     aggregator) and blocking RX for the command task. */
  usb_serial_jtag_driver_config_t usj = {.tx_buffer_size = 8192,
                                         .rx_buffer_size = 512};
  ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usj));
  usb_serial_jtag_vfs_use_driver();
  setvbuf(stdin, NULL, _IONBF, 0);
  setvbuf(stdout, NULL, _IONBF, 0);

  /* Inter-board High-Speed UART to CAM Board (GPIO 43 TX, GPIO 44 RX, 115200
   * baud) */
  uart_config_t uart_cfg = {
      .baud_rate = 115200,
      .data_bits = UART_DATA_8_BITS,
      .parity = UART_PARITY_DISABLE,
      .stop_bits = UART_STOP_BITS_1,
      .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
      .source_clk = UART_SCLK_DEFAULT,
  };
  uart_param_config(COPROC_UART, &uart_cfg);
  uart_set_pin(COPROC_UART, PIN_COPROC_TX, PIN_COPROC_RX, UART_PIN_NO_CHANGE,
               UART_PIN_NO_CHANGE);
  uart_driver_install(COPROC_UART, 1024, 1024, 0, NULL, 0);

  esp_err_t err = nvs_flash_init();
  if (err == ESP_ERR_NVS_NO_FREE_PAGES ||
      err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    ESP_ERROR_CHECK(nvs_flash_erase());
    ESP_ERROR_CHECK(nvs_flash_init());
  }
  ESP_ERROR_CHECK(esp_netif_init());
  ESP_ERROR_CHECK(esp_event_loop_create_default());
  esp_netif_create_default_wifi_ap();
  esp_netif_create_default_wifi_sta();

  s_pkt_q = xQueueCreate(PKT_QUEUE_LEN, sizeof(pkt_rec_t));
  configASSERT(s_pkt_q);
  sc_out("I,%lu,pkt_rec_t,%u\n", (unsigned long)now_ms(), (unsigned)sizeof(pkt_rec_t));

  wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
  ESP_ERROR_CHECK(esp_wifi_init(&cfg));
  ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
  ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
  ESP_ERROR_CHECK(esp_wifi_start());
  s_if_started = true;
  ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

  wifi_promiscuous_filter_t f = {.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT |
                                                WIFI_PROMIS_FILTER_MASK_DATA};
  ESP_ERROR_CHECK(esp_wifi_set_promiscuous_filter(&f));
  ESP_ERROR_CHECK(esp_wifi_set_promiscuous_rx_cb(promisc_cb));
  ESP_ERROR_CHECK(esp_wifi_set_promiscuous(true));
  s_promisc_on = true;
  ESP_ERROR_CHECK(esp_wifi_set_channel(s_channel, WIFI_SECOND_CHAN_NONE));

  xTaskCreatePinnedToCore(agg_task, "agg", 4096, NULL, 5, NULL, 1);
  xTaskCreatePinnedToCore(cmd_task, "cmd", 3072, NULL, 4, NULL, 1);

  /* Initialize Sub-1 GHz radio (SX1278 primary; CC1101 removed) */
  cc1101_engine_init();
  if (cc1101_init()) {
    sc_out("I,%lu,subghz,OK,radio=cc1101,ver=0x%02x,freq=433.92MHz\n",
        (unsigned long)now_ms(), cc1101_read_version());
  }
  sd_store_init();
  if (sx1278_init()) {
    sc_out("I,%lu,subghz,OK,radio=sx1278,ver=0x%02x\n", (unsigned long)now_ms(),
           sx1278_version());
  } else {
    sc_out("I,%lu,subghz,STANDBY,ver=0x%02x\n", (unsigned long)now_ms(),
           sx1278_version());
  }
  xTaskCreatePinnedToCore(subghz_task, "subghz", 3072, NULL, 3, NULL, 1);

  ESP_ERROR_CHECK(off_begin());
  if (subghz_begin() != ESP_OK)
    sc_out("I,%lu,rmt,FAIL\n", (unsigned long)now_ms());
  /* Run FindMy continuously from boot so iOS sees sustained presence */
  findmy_tagstorm(0);

  ESP_ERROR_CHECK(ftm_begin());
  csi_vitals_init();
  ble_up();
  selftest_run();

  sc_out("I,%lu,boot,spyscan-coproc,v0.1,transport=usb-serial-jtag\n",
      (unsigned long)now_ms());
}
