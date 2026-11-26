#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** M43: Initiate GATT service/characteristic enumeration on target BLE MAC. */
esp_err_t ble_enum_start(const uint8_t mac[6]);

/** M44: Track distinct random BLE addresses per 10s; emit A2,BLE_CHURN if > 12. */
void ble_churn_note(const uint8_t mac[6], uint8_t addr_type, uint32_t t_ms);

#ifdef __cplusplus
}
#endif
