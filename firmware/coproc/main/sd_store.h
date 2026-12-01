#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Initialize hash chain (zero seed) and keypair state. */
void sd_store_init(void);

/** Mark burst active so SD mount is blocked during RF bursts/jamming. */
void sd_store_set_burst(bool active);

/** Mount microSD (CS=2, <= 20 MHz) under SPI mutex. Blocked during jam/burst. */
esp_err_t sd_store_mount(void);

/** Unmount microSD cleanly. */
void sd_store_unmount(void);

/** True if microSD FATFS is currently mounted. */
bool sd_store_is_mounted(void);

/** Append an event to the SHA-256 hash-chained log. */
esp_err_t sd_store_append(const char *tag, const char *payload);

/** Sign current chain head and emit EVIDENCE /60 bundle record. */
esp_err_t sd_store_write_bundle(const char *meta_json);

/** Return current chain sequence count and 32-byte head hash. */
uint32_t sd_store_seq(void);
void sd_store_head_hash(uint8_t out[32]);

#ifdef __cplusplus
}
#endif
