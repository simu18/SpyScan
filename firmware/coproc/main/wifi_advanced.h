#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

extern volatile bool s_karma;

void karma_on(bool on);
void karma_probe(const uint8_t *h, uint16_t len, uint8_t ch, uint32_t t);

void csa_herd(const uint8_t *bssid, uint8_t new_ch, uint8_t count);

void hunt_on(bool on);
void hunt_frame(const uint8_t *h, uint16_t len, uint8_t subtype, uint32_t t);

esp_err_t pmkid_probe(const uint8_t *bssid, uint8_t ch);
void pmkid_extract(const uint8_t *bssid, const uint8_t *sta, const uint8_t *eap,
                   uint16_t len);
void pmkid_cache_ssid(const uint8_t *ssid, uint8_t slen);

void wps_m1_identity(const uint8_t *eap, uint16_t len, const uint8_t *bssid,
                     const uint8_t *sta);

void sae_flood(const uint8_t *bssid, uint8_t ch, uint16_t count);
void sae_note_auth(const uint8_t *bssid, const uint8_t *h, uint16_t len);
