#include "selftest.h"
#include "cc1101.h"
#include "sd_store.h"
#include "sx1278.h"
#include "driver/uart.h"
#include "esp_bt.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "spyscan_out.h"
#include <stdbool.h>
#include <stdint.h>

static uint32_t st_now_ms(void) {
  return (uint32_t)(esp_timer_get_time() / 1000);
}

static void emit_st(const char *mod, bool ok, int *pass, int *fail) {
  if (ok)
    (*pass)++;
  else
    (*fail)++;
  sc_out("ST,%lu,%s,%s\n", (unsigned long)st_now_ms(), mod,
         ok ? "PASS" : "FAIL");
}

void selftest_run(void) {
  int pass = 0, fail = 0;

  wifi_mode_t mode = WIFI_MODE_NULL;
  emit_st("wifi", esp_wifi_get_mode(&mode) == ESP_OK && mode != WIFI_MODE_NULL,
          &pass, &fail);

  emit_st("uart", uart_is_driver_installed(UART_NUM_1), &pass, &fail);
  emit_st("cc1101", cc1101_is_connected(), &pass, &fail);
  if (sx1278_present()) {
    emit_st("sx1278", true, &pass, &fail);
  } else {
    sc_out("ST,%lu,sx1278,WARN,not_wired,ver=0x%02x\n",
           (unsigned long)st_now_ms(), sx1278_version());
  }
  if (sd_store_is_mounted()) {
    emit_st("sd", true, &pass, &fail);
  } else {
    sc_out("ST,%lu,sd,WARN,not_inserted\n", (unsigned long)st_now_ms());
  }
  emit_st("ble", esp_bt_controller_get_status() == ESP_BT_CONTROLLER_STATUS_ENABLED,
          &pass, &fail);

  size_t free_int = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
  emit_st("heap", free_int > 32768, &pass, &fail);

#ifdef CONFIG_ESP_WIFI_CSI_ENABLED
  emit_st("csi", true, &pass, &fail);
#else
  emit_st("csi", false, &pass, &fail);
#endif

#ifdef CONFIG_ESP_WIFI_FTM_ENABLE
  emit_st("ftm", true, &pass, &fail);
#else
  emit_st("ftm", false, &pass, &fail);
#endif

  sc_out("I,%lu,selftest,done,pass=%d,fail=%d\n", (unsigned long)st_now_ms(),
         pass, fail);
}
