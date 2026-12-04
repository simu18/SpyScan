#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SPY_SPI_HOST SPI2_HOST
#define SPY_SPI_MOSI 11
#define SPY_SPI_SCK  12
#define SPY_SPI_MISO 13

#define PIN_CC1101_CS  21
#define PIN_SX1278_NSS 46
#define PIN_SX1278_RST 3
#define PIN_SX1278_DIO0 8

/* Dedicated SPI3 bus for microSD (isolates 5V LVC125A MISO from CC1101/SX1278) */
#define SPY_SD_SPI_HOST SPI3_HOST
#define PIN_SD_CS       2
#define PIN_SD_MOSI     41
#define PIN_SD_SCK      42
#define PIN_SD_MISO     39

/** Initialize shared SPI2 bus and deselect all CS pins (CC1101, SX1278, SD). */
esp_err_t spy_spi_bus_init(void);

/** Acquire the shared SPI bus mutex. Returns false on timeout. */
bool spy_spi_lock(uint32_t timeout_ms);

/** Release the shared SPI bus mutex. */
void spy_spi_unlock(void);

#ifdef __cplusplus
}
#endif
