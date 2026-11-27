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
bool subghz_decode_last(size_t n, uint32_t *out_code);
size_t subghz_loopback(void);
size_t subghz_inject_ev1527(uint32_t code24);
void subghz_compass_enable(bool on);
void subghz_compass_feed(int8_t rssi, uint32_t t_ms);