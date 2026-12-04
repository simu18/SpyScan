#include "sx1278.h"
#include "cc1101.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "spi_bus.h"
#include "spyscan_out.h"

#define REG_OP_MODE 0x01
#define REG_BITRATE_MSB 0x02
#define REG_BITRATE_LSB 0x03
#define REG_FRF_MSB 0x06
#define REG_FRF_MID 0x07
#define REG_FRF_LSB 0x08
#define REG_PA_CONFIG 0x09
#define REG_RSSI_VALUE_FSK 0x11
#define REG_PKT_RSSI_LORA 0x1A
#define REG_RSSI_VALUE_LORA 0x1B
#define REG_MODEM_CONFIG_1 0x1D
#define REG_MODEM_CONFIG_2 0x1E
#define REG_VERSION 0x42
#define REG_PA_DAC 0x4D

#define MODE_LONG_RANGE 0x80
#define MODE_SLEEP 0x00
#define MODE_STDBY 0x01
#define MODE_TX 0x03
#define MODE_RX_CONTINUOUS 0x05

static spi_device_handle_t s_spi = NULL;
static bool s_present = false;
static bool s_lora_mode = true;
static uint8_t s_version = 0;

static uint8_t sx_read_reg_locked(uint8_t reg) {
  if (!s_spi) {
    return 0;
  }
  uint8_t tx[2] = {(uint8_t)(reg & 0x7F), 0x00};
  uint8_t rx[2] = {0, 0};
  spi_transaction_t t = {.length = 16, .tx_buffer = tx, .rx_buffer = rx};
  gpio_set_level(PIN_SX1278_NSS, 0);
  spi_device_polling_transmit(s_spi, &t);
  gpio_set_level(PIN_SX1278_NSS, 1);
  return rx[1];
}

static void sx_write_reg_locked(uint8_t reg, uint8_t val) {
  if (!s_spi) {
    return;
  }
  uint8_t tx[2] = {(uint8_t)(reg | 0x80), val};
  spi_transaction_t t = {.length = 16, .tx_buffer = tx};
  gpio_set_level(PIN_SX1278_NSS, 0);
  spi_device_polling_transmit(s_spi, &t);
  gpio_set_level(PIN_SX1278_NSS, 1);
}

bool sx1278_init(void) {
  if (spy_spi_bus_init() != ESP_OK) {
    return false;
  }

  gpio_config_t rst_cfg = {
      .pin_bit_mask = 1ULL << PIN_SX1278_RST,
      .mode = GPIO_MODE_OUTPUT,
      .pull_up_en = GPIO_PULLUP_DISABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };
  gpio_config(&rst_cfg);

  gpio_config_t dio_cfg = {
      .pin_bit_mask = 1ULL << PIN_SX1278_DIO0,
      .mode = GPIO_MODE_INPUT,
      .pull_up_en = GPIO_PULLUP_DISABLE,
      .pull_down_en = GPIO_PULLDOWN_DISABLE,
      .intr_type = GPIO_INTR_DISABLE,
  };
  gpio_config(&dio_cfg);

  if (!s_spi) {
    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = 4 * 1000 * 1000,
        .mode = 0,
        .spics_io_num = -1,
        .queue_size = 2,
    };
    if (spi_bus_add_device(SPY_SPI_HOST, &devcfg, &s_spi) != ESP_OK) {
      return false;
    }
  }

  /* Hardware reset pulse */
  gpio_set_level(PIN_SX1278_RST, 0);
  vTaskDelay(pdMS_TO_TICKS(5));
  gpio_set_level(PIN_SX1278_RST, 1);
  vTaskDelay(pdMS_TO_TICKS(10));

  if (!spy_spi_lock(50)) {
    return false;
  }
  s_version = sx_read_reg_locked(REG_VERSION);
  s_present = (s_version == SX1278_EXPECTED_VERSION);
  if (s_present) {
    sx_write_reg_locked(REG_OP_MODE, MODE_LONG_RANGE | MODE_SLEEP);
    sx_write_reg_locked(REG_OP_MODE, MODE_LONG_RANGE | MODE_STDBY);
    s_lora_mode = true;
  }
  spy_spi_unlock();
  return s_present;
}

bool sx1278_present(void) { return s_present; }
uint8_t sx1278_version(void) { return s_version; }

esp_err_t sx1278_set_freq(uint32_t freq_hz) {
  if (!s_present) {
    return ESP_ERR_NOT_FOUND;
  }
  uint64_t frf = ((uint64_t)freq_hz << 19) / 32000000ULL;
  if (!spy_spi_lock(50)) {
    return ESP_ERR_TIMEOUT;
  }
  sx_write_reg_locked(REG_FRF_MSB, (uint8_t)((frf >> 16) & 0xFF));
  sx_write_reg_locked(REG_FRF_MID, (uint8_t)((frf >> 8) & 0xFF));
  sx_write_reg_locked(REG_FRF_LSB, (uint8_t)(frf & 0xFF));
  spy_spi_unlock();
  return ESP_OK;
}

esp_err_t sx1278_set_mode_lora(uint8_t sf, uint8_t bw_reg, uint8_t cr) {
  if (!s_present) {
    return ESP_ERR_NOT_FOUND;
  }
  if (sf < 6)
    sf = 6;
  if (sf > 12)
    sf = 12;
  if (cr < 1)
    cr = 1;
  if (cr > 4)
    cr = 4;
  if (!spy_spi_lock(50)) {
    return ESP_ERR_TIMEOUT;
  }
  sx_write_reg_locked(REG_OP_MODE, MODE_LONG_RANGE | MODE_SLEEP);
  sx_write_reg_locked(REG_OP_MODE, MODE_LONG_RANGE | MODE_STDBY);
  sx_write_reg_locked(REG_MODEM_CONFIG_1,
                      (uint8_t)(((bw_reg & 0x0F) << 4) | ((cr & 0x07) << 1)));
  sx_write_reg_locked(REG_MODEM_CONFIG_2, (uint8_t)((sf << 4) | 0x04));
  sx_write_reg_locked(REG_OP_MODE, MODE_LONG_RANGE | MODE_RX_CONTINUOUS);
  s_lora_mode = true;
  spy_spi_unlock();
  return ESP_OK;
}

esp_err_t sx1278_set_mode_fsk(uint32_t bitrate_bps) {
  if (!s_present) {
    return ESP_ERR_NOT_FOUND;
  }
  if (bitrate_bps < 1200)
    bitrate_bps = 1200;
  uint16_t br = (uint16_t)(32000000UL / bitrate_bps);
  if (!spy_spi_lock(50)) {
    return ESP_ERR_TIMEOUT;
  }
  sx_write_reg_locked(REG_OP_MODE, MODE_SLEEP);
  sx_write_reg_locked(REG_BITRATE_MSB, (uint8_t)(br >> 8));
  sx_write_reg_locked(REG_BITRATE_LSB, (uint8_t)(br & 0xFF));
  sx_write_reg_locked(REG_OP_MODE, MODE_RX_CONTINUOUS);
  s_lora_mode = false;
  spy_spi_unlock();
  return ESP_OK;
}

esp_err_t sx1278_set_tx_power_20dbm(bool enable) {
  if (!s_present) {
    return ESP_ERR_NOT_FOUND;
  }
  if (!spy_spi_lock(50)) {
    return ESP_ERR_TIMEOUT;
  }
  if (enable) {
    sx_write_reg_locked(REG_PA_DAC, 0x87);    /* +20 dBm PA_BOOST mode */
    sx_write_reg_locked(REG_PA_CONFIG, 0xFF); /* PA_BOOST + max power */
  } else {
    sx_write_reg_locked(REG_PA_DAC, 0x84);
    sx_write_reg_locked(REG_PA_CONFIG, 0x8F); /* +17 dBm */
  }
  spy_spi_unlock();
  return ESP_OK;
}

int sx1278_read_rssi(void) {
  if (!s_present || !spy_spi_lock(20)) {
    return -127;
  }
  int rssi = -127;
  if (s_lora_mode) {
    rssi = -157 + (int)sx_read_reg_locked(REG_RSSI_VALUE_LORA);
  } else {
    rssi = -(int)(sx_read_reg_locked(REG_RSSI_VALUE_FSK) / 2);
  }
  if (rssi < -127)
    rssi = -127;
  if (rssi > 0)
    rssi = 0;
  spy_spi_unlock();
  return rssi;
}

int sx1278_sweep_bins(uint32_t start_hz, uint32_t step_hz, int steps,
                      int8_t *bins_out, int *peak_rssi_out,
                      uint32_t *peak_freq_out) {
  int peak_rssi = -127;
  uint32_t peak_freq = start_hz;
  if (!s_present || steps <= 0) {
    if (peak_rssi_out)
      *peak_rssi_out = peak_rssi;
    if (peak_freq_out)
      *peak_freq_out = peak_freq;
    return 0;
  }
  for (int i = 0; i < steps; i++) {
    uint32_t f = start_hz + (uint32_t)i * step_hz;
    sx1278_set_freq(f);
    vTaskDelay(pdMS_TO_TICKS(5));
    int r = sx1278_read_rssi();
    if (r < -127)
      r = -127;
    if (r > 0)
      r = 0;
    if (bins_out)
      bins_out[i] = (int8_t)r;
    if (r > peak_rssi) {
      peak_rssi = r;
      peak_freq = f;
    }
  }
  if (peak_rssi_out)
    *peak_rssi_out = peak_rssi;
  if (peak_freq_out)
    *peak_freq_out = peak_freq;
  sc_out("G,%lu,%lu,%d,sx1278_sweep\n",
         (unsigned long)(esp_timer_get_time() / 1000),
         (unsigned long)(peak_freq / 1000), peak_rssi);
  return steps;
}

int sx1278_sweep(uint32_t start_hz, uint32_t step_hz, int steps,
                 int *peak_rssi_out, uint32_t *peak_freq_out) {
  return sx1278_sweep_bins(start_hz, step_hz, steps, NULL, peak_rssi_out,
                           peak_freq_out);
}

esp_err_t sx1278_jam(bool on) {
  if (!s_present)
    return ESP_ERR_NOT_FOUND;
  if (on) {
    sx1278_set_freq(433920000);
    sx1278_set_tx_power_20dbm(true);
    if (!spy_spi_lock(50))
      return ESP_ERR_TIMEOUT;
    sx_write_reg_locked(REG_OP_MODE, 0x03); /* FSK TX continuous */
    spy_spi_unlock();
  } else {
    sx1278_set_mode_fsk(4800);
  }
  return ESP_OK;
}

esp_err_t sx1278_relay_cc1101(uint32_t rx_freq_hz, uint32_t tx_freq_hz) {
  if (!s_present) {
    return ESP_ERR_NOT_FOUND;
  }
  cc1101_set_frequency(rx_freq_hz);
  vTaskDelay(pdMS_TO_TICKS(5));
  int8_t cc_rssi = cc1101_read_rssi();
  sx1278_set_freq(tx_freq_hz);
  sc_out("G,%lu,%lu,%d,dual_band_relay\n",
         (unsigned long)(esp_timer_get_time() / 1000),
         (unsigned long)(tx_freq_hz / 1000), (int)cc_rssi);
  return ESP_OK;
}
