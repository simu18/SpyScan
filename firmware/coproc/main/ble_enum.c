#include "ble_enum.h"
#include "ble_spam.h"
#include "esp_gattc_api.h"
#include "esp_gap_ble_api.h"
#include "esp_gatt_common_api.h"
#include "esp_timer.h"
#include "spyscan_out.h"
#include <math.h>
#include <string.h>

static uint32_t be_now_ms(void) {
  return (uint32_t)(esp_timer_get_time() / 1000);
}

/* ---------------- M44: BLE MAC churn detector ---------------- */
#define CHURN_SLOTS 32
typedef struct {
  uint8_t mac[6];
  uint32_t t_ms;
} churn_slot_t;
static churn_slot_t s_churn[CHURN_SLOTS];
static uint32_t s_last_churn_alert = 0;

void ble_churn_note(const uint8_t mac[6], uint8_t addr_type, uint32_t t_ms) {
  /* Random addresses have addr_type != BLE_ADDR_TYPE_PUBLIC (0). */
  if (addr_type == BLE_ADDR_TYPE_PUBLIC)
    return;

  int free_i = -1, old_i = 0;
  for (int i = 0; i < CHURN_SLOTS; i++) {
    if (s_churn[i].t_ms > 0 && t_ms - s_churn[i].t_ms > 10000) {
      s_churn[i].t_ms = 0; /* expire >10 s */
    }
    if (s_churn[i].t_ms > 0 && memcmp(s_churn[i].mac, mac, 6) == 0) {
      s_churn[i].t_ms = t_ms;
      return;
    }
    if (s_churn[i].t_ms == 0 && free_i < 0)
      free_i = i;
    if (s_churn[i].t_ms < s_churn[old_i].t_ms)
      old_i = i;
  }
  int slot = (free_i >= 0) ? free_i : old_i;
  memcpy(s_churn[slot].mac, mac, 6);
  s_churn[slot].t_ms = t_ms;

  int active = 0;
  for (int i = 0; i < CHURN_SLOTS; i++) {
    if (s_churn[i].t_ms > 0 && t_ms - s_churn[i].t_ms <= 10000)
      active++;
  }
  if (active > 12 && t_ms - s_last_churn_alert > 5000) {
    s_last_churn_alert = t_ms;
    sc_out("A2,%lu,BLE_CHURN,%d\n", (unsigned long)t_ms, active);
  }
}

/* ---------------- M43: GATT enumeration ---------------- */
static esp_gatt_if_t s_gattc_if = ESP_GATT_IF_NONE;
static bool s_gattc_reg = false;
static uint8_t s_target_mac[6];
static bool s_enum_pending = false;
static uint8_t s_enum_retries = 0;

static esp_err_t gattc_open_target(esp_gatt_if_t gattc_if, uint8_t *bda) {
#if (BLE_50_FEATURE_SUPPORT == TRUE)
  return esp_ble_gattc_aux_open(gattc_if, bda, BLE_ADDR_TYPE_PUBLIC, true);
#else
  return esp_ble_gattc_open(gattc_if, bda, BLE_ADDR_TYPE_PUBLIC, true);
#endif
}

static void gattc_cb(esp_gattc_cb_event_t event, esp_gatt_if_t gattc_if,
                     esp_ble_gattc_cb_param_t *param) {
  switch (event) {
    case ESP_GATTC_REG_EVT:
      s_gattc_if = gattc_if;
      if (s_enum_pending) {
        s_enum_pending = false;
        gattc_open_target(s_gattc_if, s_target_mac);
      }
      break;
    case ESP_GATTC_OPEN_EVT:
      if (param->open.status == ESP_GATT_OK) {
        s_enum_retries = 0;
        esp_ble_gattc_search_service(gattc_if, param->open.conn_id, NULL);
      } else if (s_enum_retries < 2) {
        s_enum_retries++;
        gattc_open_target(gattc_if, s_target_mac);
      } else {
        sc_out("X,%lu,enum,0,open_err_%d\n", (unsigned long)be_now_ms(),
               param->open.status);
      }
      break;
    case ESP_GATTC_SEARCH_RES_EVT: {
      esp_bt_uuid_t *u = &param->search_res.srvc_id.uuid;
      if (u->len == ESP_UUID_LEN_16) {
        sc_out("X,%lu,enum,0x%04x\n", (unsigned long)be_now_ms(), u->uuid.uuid16);
      } else if (u->len == ESP_UUID_LEN_128) {
        sc_out("X,%lu,enum,%02x%02x%02x%02x\n", (unsigned long)be_now_ms(),
               u->uuid.uuid128[15], u->uuid.uuid128[14],
               u->uuid.uuid128[13], u->uuid.uuid128[12]);
      }
      break;
    }
    case ESP_GATTC_SEARCH_CMPL_EVT:
      sc_out("X,%lu,enum,done\n", (unsigned long)be_now_ms());
      esp_ble_gattc_close(gattc_if, param->search_cmpl.conn_id);
      break;
    default:
      break;
  }
}

esp_err_t ble_enum_start(const uint8_t mac[6]) {
  if (!ble_up())
    return ESP_FAIL;
  s_enum_retries = 0;
  memcpy(s_target_mac, mac, 6);
  if (!s_gattc_reg) {
    s_gattc_reg = true;
    s_enum_pending = true;
    esp_ble_gattc_register_callback(gattc_cb);
    return esp_ble_gattc_app_register(0);
  }
  if (s_gattc_if != ESP_GATT_IF_NONE) {
    return gattc_open_target(s_gattc_if, s_target_mac);
  }
  return ESP_ERR_INVALID_STATE;
}

static bool s_scan_on = false;
static bool s_gap_reg = false;
static uint32_t s_last_trk = 0;

static void gap_scan_cb(esp_gap_ble_cb_event_t event,
                        esp_ble_gap_cb_param_t *param) {
  if (event == ESP_GAP_BLE_SET_EXT_SCAN_PARAMS_COMPLETE_EVT && s_scan_on) {
    esp_ble_gap_start_ext_scan(30, 0);
  } else if (event == ESP_GAP_BLE_EXT_ADV_REPORT_EVT && s_scan_on) {
    const esp_ble_gap_ext_adv_report_t *r = &param->ext_adv_report.params;
    uint32_t t_ms = be_now_ms();
    ble_churn_note(r->addr, r->addr_type, t_ms);
    const uint8_t *d = r->adv_data;
    int len = r->adv_data_len;
    for (int i = 0; i + 4 <= len;) {
      uint8_t flen = d[i];
      if (!flen || i + 1 + flen > len)
        break;
      if (d[i + 1] == 0xFF && flen >= 4) {
        uint16_t mfr = (uint16_t)d[i + 2] | ((uint16_t)d[i + 3] << 8);
        if (mfr == 0x004C || mfr == 0x0075 || mfr == 0xA4C1) {
          if (t_ms - s_last_trk >= 500) {
            s_last_trk = t_ms;
            double exp_val = (-59.0 - (double)r->rssi) / 20.0;
            int dist_cm = (int)(pow(10.0, exp_val) * 100.0);
            if (dist_cm < 10) dist_cm = 10;
            if (dist_cm > 999) dist_cm = 999;
            sc_out("L,1,1,%d,%d\n", (int)r->rssi, dist_cm);
            sc_out("X,%lu,ble_tracker,0x%04x,%d,%d\n", (unsigned long)t_ms,
                   (unsigned)mfr, (int)r->rssi, dist_cm);
          }
          break;
        }
      }
      i += 1 + flen;
    }
  }
}

esp_err_t ble_scan_enable(bool on) {
  if (on) {
    if (!ble_up())
      return ESP_FAIL;
    if (!s_gap_reg) {
      s_gap_reg = true;
      esp_ble_gap_register_callback(gap_scan_cb);
    }
    s_scan_on = true;
    static esp_ble_ext_scan_params_t sp = {
        .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
        .filter_policy = BLE_SCAN_FILTER_ALLOW_ALL,
        .scan_duplicate = BLE_SCAN_DUPLICATE_DISABLE,
        .cfg_mask = ESP_BLE_GAP_EXT_SCAN_CFG_UNCODE_MASK,
        .uncoded_cfg = {.scan_type = BLE_SCAN_TYPE_PASSIVE,
                        .scan_interval = 0x50,
                        .scan_window = 0x30},
    };
    esp_err_t e = esp_ble_gap_set_ext_scan_params(&sp);
    sc_out("I,%lu,ble_scan,on\n", (unsigned long)be_now_ms());
    return e;
  } else {
    s_scan_on = false;
    esp_ble_gap_stop_ext_scan();
    sc_out("I,%lu,ble_scan,off\n", (unsigned long)be_now_ms());
    return ESP_OK;
  }
}
