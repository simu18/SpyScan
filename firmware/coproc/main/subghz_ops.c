/*
 * subghz_ops.c — CC1101 async-OOK record / replay / jam via RMT.
 *
 * RX data comes in on GDO2, TX data goes out on GDO0. Separate pins, separate
 * RMT channels, so RX stays armed during transmit.
 */
#include "cc1101.h"
#include "sx1278.h"
#include "driver/rmt_encoder.h"
#include "driver/rmt_rx.h"
#include "driver/rmt_tx.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "spyscan_out.h"
#include "ook_decode.h"
#include <string.h>

static const char *TAG __attribute__((unused)) = "subghz";

#define RMT_RES_HZ 1000000
#define MAX_SYM 8192

static rmt_channel_handle_t s_rx, s_tx;
static rmt_encoder_handle_t s_copy;
static rmt_symbol_word_t s_sym[MAX_SYM];
static volatile size_t s_nsym = 0;
static volatile bool s_jamming = false;
static bool s_rmt_up = false;

static inline uint32_t now_ms(void) {
  return (uint32_t)(esp_timer_get_time() / 1000);
}

static bool IRAM_ATTR on_rx_done(rmt_channel_handle_t ch,
                                 const rmt_rx_done_event_data_t *ed,
                                 void *ctx) {
  s_nsym = ed->num_symbols;
  return false;
}

esp_err_t subghz_begin(void) {
  if (s_rmt_up)
    return ESP_OK;

  rmt_tx_channel_config_t tc = {
      .gpio_num = PIN_CC1101_GDO0,
      .clk_src = RMT_CLK_SRC_DEFAULT,
      .resolution_hz = RMT_RES_HZ,
      .mem_block_symbols = 64,
      .trans_queue_depth = 4,
      .flags.with_dma = true,
  };
  esp_err_t e = rmt_new_tx_channel(&tc, &s_tx);
  if (e != ESP_OK)
    return e;

  rmt_copy_encoder_config_t cec = {};
  e = rmt_new_copy_encoder(&cec, &s_copy);
  if (e != ESP_OK)
    return e;

  e = rmt_enable(s_tx);
  if (e != ESP_OK)
    return e;

  rmt_rx_channel_config_t rc = {
      .gpio_num = PIN_CC1101_GDO2,
      .clk_src = RMT_CLK_SRC_DEFAULT,
      .resolution_hz = RMT_RES_HZ,
      .mem_block_symbols = 64,
      .flags.with_dma = true,
  };
  e = rmt_new_rx_channel(&rc, &s_rx);
  if (e != ESP_OK)
    return e;

  rmt_rx_event_callbacks_t cbs = {.on_recv_done = on_rx_done};
  rmt_rx_register_event_callbacks(s_rx, &cbs, NULL);
  rmt_enable(s_rx);

  s_rmt_up = true;
  return ESP_OK;
}

/* Capture one burst. Returns symbol count, 0 on timeout/noise. */
size_t subghz_record(uint32_t window_ms) {
  if (!s_rmt_up && subghz_begin() != ESP_OK)
    return 0;
  if (s_jamming)
    return 0;

  cc1101_async_rx(); /* OOK async RX, PKTCTRL0 = 0x32 */

  rmt_enable(s_rx);
  rmt_receive_config_t rc = {
      .signal_range_min_ns = 200,
      .signal_range_max_ns = 60000000,
  };
  s_nsym = 0;
  rmt_receive(s_rx, s_sym, sizeof s_sym, &rc);

  uint32_t t0 = now_ms();
  while (!s_nsym && now_ms() - t0 < window_ms)
    vTaskDelay(1);
  rmt_disable(s_rx);

  size_t n = s_nsym;
  if (n && s_sym[n - 1].duration1 == 0)
    n--; /* trim terminator */
  if (n < 24)
    return 0; /* noise blip */
  return n;
}

esp_err_t subghz_replay(size_t n, uint8_t times) {
  if (!s_rmt_up || n < 8)
    return ESP_ERR_INVALID_ARG;

  cc1101_async_tx();
  rmt_transmit_config_t tc = {.loop_count = 0};
  for (uint8_t i = 0; i < times; i++) {
    esp_err_t e =
        rmt_transmit(s_tx, s_copy, s_sym, n * sizeof(rmt_symbol_word_t), &tc);
    sc_tx_log("rmt_tx", (int)e);
    if (e != ESP_OK)
      return e;
    rmt_tx_wait_all_done(s_tx, 1000);
    vTaskDelay(pdMS_TO_TICKS(20));
  }
  cc1101_async_rx();
  return ESP_OK;
}

esp_err_t subghz_jam(bool on) {
  if (on) {
    if (!s_rmt_up && subghz_begin() != ESP_OK)
      return ESP_FAIL;
    if (s_jamming)
      return ESP_OK;
    cc1101_async_tx();

    /* One 2 kHz square-wave symbol, transmitted forever. Chops the OOK
       carrier at audio rate, which is what deafens AM receivers. */
    static rmt_symbol_word_t sq = {
        .level0 = 1, .duration0 = 250, .level1 = 0, .duration1 = 250};
    rmt_transmit_config_t tc = {.loop_count = -1};
    esp_err_t je = rmt_transmit(s_tx, s_copy, &sq, sizeof sq, &tc);
    sc_tx_log("subghz_jam", (int)je);
    esp_err_t sxe = sx1278_jam(true);
    sc_tx_log("sx1278_jam", (int)sxe);
    s_jamming = true;
    sc_out("G,%lu,%lu,0,jam_on\n", (unsigned long)now_ms(), cc1101_freq_khz());
  } else {
    if (!s_jamming)
      return ESP_OK;
    rmt_disable(s_tx);
    rmt_enable(s_tx);
    s_jamming = false;
    sx1278_jam(false);
    cc1101_async_rx();
    sc_out("G,%lu,%lu,0,jam_off\n", (unsigned long)now_ms(), cc1101_freq_khz());
  }
  return ESP_OK;
}

bool subghz_jamming(void) { return s_jamming; }

bool subghz_decode_last(size_t n, uint32_t *out_code) {
  if (n < 25) return false;
  if (n > 256) n = 256;
  uint16_t hi[256], lo[256];
  for (size_t i = 0; i < n; i++) {
    hi[i] = s_sym[i].duration0;
    lo[i] = s_sym[i].duration1;
  }
  uint32_t code = 0;
  if (!ook_decode_ev1527(hi, lo, n, &code)) return false;
  if (out_code) *out_code = code;
  sc_out("G,%lu,%lu,0x%06X,decode\n", (unsigned long)now_ms(),
         cc1101_freq_khz(), (unsigned)code);
  return true;
}

size_t subghz_inject_ev1527(uint32_t code24) {
  /* Sync pulse: 300 us high, 9300 us low (31*T, T=300us) */
  s_sym[0] = (rmt_symbol_word_t){.level0 = 1, .duration0 = 300,
                                 .level1 = 0, .duration1 = 9300};
  for (int i = 0; i < 24; i++) {
    bool bit = ((code24 >> (23 - i)) & 1u) != 0;
    s_sym[1 + i] = (rmt_symbol_word_t){
        .level0 = 1,
        .duration0 = bit ? 900 : 300,
        .level1 = 0,
        .duration1 = bit ? 300 : 900,
    };
  }
  return 25;
}

size_t subghz_loopback(void) {
  if (!s_rmt_up && subghz_begin() != ESP_OK)
    return 0;
  static rmt_symbol_word_t tx_sym[25];
  tx_sym[0] = (rmt_symbol_word_t){.level0 = 1, .duration0 = 300,
                                  .level1 = 0, .duration1 = 9300};
  for (int i = 0; i < 24; i++) {
    bool bit = ((0xA55A0Fu >> (23 - i)) & 1u) != 0;
    tx_sym[1 + i] = (rmt_symbol_word_t){
        .level0 = 1,
        .duration0 = bit ? 900 : 300,
        .level1 = 0,
        .duration1 = bit ? 300 : 900,
    };
  }
  rmt_receive_config_t rc = {
      .signal_range_min_ns = 1000,
      .signal_range_max_ns = 20000000,
  };
  s_nsym = 0;
  memset(s_sym, 0, sizeof(tx_sym));
  if (rmt_receive(s_rx, s_sym, sizeof(s_sym), &rc) != ESP_OK)
    return 0;
  rmt_transmit_config_t tc = {.loop_count = 0};
  esp_err_t le = rmt_transmit(s_tx, s_copy, tx_sym, sizeof(tx_sym), &tc);
  sc_tx_log("rmt_loop", (int)le);
  if (le != ESP_OK) {
    rmt_disable(s_rx);
    rmt_enable(s_rx);
    return 0;
  }
  rmt_tx_wait_all_done(s_tx, 500);
  uint32_t t0 = now_ms();
  while (!s_nsym && now_ms() - t0 < 250)
    vTaskDelay(1);
  rmt_disable(s_rx);
  rmt_enable(s_rx);
  size_t n = s_nsym;
  if (n && s_sym[n - 1].duration1 == 0)
    n--;
  return (n >= 24) ? n : 0;
}

static bool s_compass_on = false;
static float s_compass_ema = 0.0f;
static int8_t s_compass_prev = 0;
static bool s_compass_init = false;
static uint32_t s_compass_last = 0;

void subghz_compass_enable(bool on) {
  s_compass_on = on;
  s_compass_init = false;
  s_compass_ema = 0.0f;
  sc_out("I,%lu,compass,%s\n", (unsigned long)now_ms(), on ? "on" : "off");
}

void subghz_compass_feed(int8_t rssi, uint32_t t_ms) {
  if (!s_compass_on)
    return;
  if (!s_compass_init) {
    s_compass_prev = rssi;
    s_compass_init = true;
    return;
  }
  float dr = (float)(rssi - s_compass_prev);
  s_compass_prev = rssi;
  s_compass_ema = 0.3f * dr + 0.7f * s_compass_ema;
  if (t_ms - s_compass_last >= 500) {
    s_compass_last = t_ms;
    const char *dir = s_compass_ema > 0.3f    ? "^^ WARMER ^^"
                      : s_compass_ema < -0.3f ? "vv COLDER vv"
                                              : "STEADY";
    sc_out("S2,%lu,%d,%.2f,%s\n", (unsigned long)t_ms, (int)rssi, s_compass_ema,
           dir);
  }
}