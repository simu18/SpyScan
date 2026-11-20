#pragma once
#include <stdint.h>
void fp_note_frame(const uint8_t *sta, uint16_t len, uint32_t t);
void fp_note_eapol(const uint8_t *sta, const uint8_t *bssid, uint32_t t);
void fp_probe(const uint8_t *bssid, const uint8_t *sta, uint8_t ch);
void fp_tick(uint32_t t);
