#pragma once
#include <stdint.h>
#include <stdbool.h>
void seq_check(const uint8_t *bssid, uint16_t seq, uint32_t t);
void seq_reset(void);
void seq_enable(bool enabled);
