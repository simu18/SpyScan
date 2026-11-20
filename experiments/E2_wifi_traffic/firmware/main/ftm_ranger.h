#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

esp_err_t ftm_begin(void);
esp_err_t ftm_range(const uint8_t *bssid, uint8_t ch);
bool ftm_busy(void);
