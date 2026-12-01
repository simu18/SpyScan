#pragma once
#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

typedef enum { ATK_IDLE = 0, ATK_DEAUTH, ATK_BEACON } atk_state_t;

esp_err_t off_begin(void);
void off_stop(void);
atk_state_t off_state(void);

void off_kick(const uint8_t *bssid, const uint8_t *sta_or_null, uint16_t count,
              uint8_t reason);
void off_beacon(uint16_t rounds);
void off_party(uint16_t rounds);
void off_steg_ssid(const char *msg, uint16_t rounds);
void off_holdoff_start(const uint8_t *bssid);
void off_holdoff_stop(void);
void off_holdoff_tick(uint32_t now_ms);

/* Pause the channel hopper while a burst owns the radio. */
void off_hop_hold(bool hold);

/* Suppress self-reception accounting for <ms> after injection. */
void off_suppress(uint32_t ms);
bool off_suppressed(void);

/* Hostile-RF accounting: someone else's deauther in the room. */
void off_note_hostile(const uint8_t *bssid);
void off_hostile_decay(void);
uint16_t off_hostile_total(void);
uint16_t off_hostile_for(const uint8_t *bssid);

/* EAPOL capture */
void cap_start(void);
void cap_stop(void);
bool cap_active(void);
void cap_note(const uint8_t *bssid, const uint8_t *sta, const uint8_t *eapol,
              uint16_t len);

/* CSI */
esp_err_t csi_arm(bool on);
bool csi_armed(void);