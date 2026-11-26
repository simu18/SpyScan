#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
esp_err_t subghz_begin(void);
size_t subghz_record(uint32_t window_ms);
esp_err_t subghz_replay(size_t n, uint8_t times);
esp_err_t subghz_jam(bool on);
bool subghz_jamming(void);