#include "spi_bus.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static SemaphoreHandle_t s_spi_mtx = NULL;
static bool s_bus_ready = false;

esp_err_t spy_spi_bus_init(void) {
  if (s_bus_ready) {
    return ESP_OK;
  }
  if (!s_spi_mtx) {
    s_spi_mtx = xSemaphoreCreateMutex();
    if (!s_spi_mtx) {
      return ESP_ERR_NO_MEM;
    }
  }

  /* Deselect all CS lines on the shared bus before initializing transactions */
  const int cs_pins[] = {PIN_CC1101_CS, PIN_SX1278_NSS, PIN_SD_CS};
  for (size_t i = 0; i < sizeof(cs_pins) / sizeof(cs_pins[0]); i++) {
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << cs_pins[i],
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);
    gpio_set_level(cs_pins[i], 1);
  }

  spi_bus_config_t buscfg = {
      .miso_io_num = SPY_SPI_MISO,
      .mosi_io_num = SPY_SPI_MOSI,
      .sclk_io_num = SPY_SPI_SCK,
      .quadwp_io_num = -1,
      .quadhd_io_num = -1,
      .max_transfer_sz = 4096,
  };
  esp_err_t err = spi_bus_initialize(SPY_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO);
  if (err == ESP_ERR_INVALID_STATE) {
    err = ESP_OK; /* Already initialized */
  }
  if (err == ESP_OK) {
    s_bus_ready = true;
  }
  return err;
}

bool spy_spi_lock(uint32_t timeout_ms) {
  if (!s_spi_mtx) {
    if (spy_spi_bus_init() != ESP_OK) {
      return false;
    }
  }
  return xSemaphoreTake(s_spi_mtx, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void spy_spi_unlock(void) {
  if (s_spi_mtx) {
    xSemaphoreGive(s_spi_mtx);
  }
}
