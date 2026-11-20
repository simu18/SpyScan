#pragma once
#include <stdbool.h>
#include <stdint.h>
void sd_beacon(const uint8_t *bssid, uint32_t t);
void sd_probe_resp(const uint8_t *bssid, bool requested, uint32_t t);
uint8_t sd_score(void);
void sd_decay(uint32_t t);
void sd_reset(void);