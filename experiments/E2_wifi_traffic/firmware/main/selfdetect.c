/*
 * selfdetect.c — notice when the room is being worked.
 * Beacon flood: many fresh locally-administered BSSIDs in a short window.
 * KARMA: a probe response for an SSID nobody probed.
 */
#include "selfdetect.h"
#include "esp_timer.h"
#include "spyscan_out.h"
#include <string.h>

#define SD_SLOTS 32
#define SD_WINDOW 3000
#define SD_FLOOD 15

typedef struct {
  uint8_t bssid[6];
  uint32_t t;
} sd_rec_t;
static sd_rec_t s_bcn[SD_SLOTS];
static uint8_t s_bcn_i;
static uint8_t s_flood_score;
static uint8_t s_karma_score;
static uint32_t s_last_flood;

static inline bool local_admin(const uint8_t *m) { return m[0] & 0x02; }

void sd_beacon(const uint8_t *bssid, uint32_t t) {
  for (int i = 0; i < SD_SLOTS; i++)
    if (s_bcn[i].t && !memcmp(s_bcn[i].bssid, bssid, 6)) {
      s_bcn[i].t = t;
      return;
    }

  s_bcn[s_bcn_i].t = t;
  memcpy(s_bcn[s_bcn_i].bssid, bssid, 6);
  s_bcn_i = (s_bcn_i + 1) % SD_SLOTS;

  if (!local_admin(bssid))
    return;

  uint16_t fresh = 0;
  for (int i = 0; i < SD_SLOTS; i++)
    if (s_bcn[i].t && (t - s_bcn[i].t) < SD_WINDOW)
      fresh++;

  if (fresh >= SD_FLOOD && (t - s_last_flood) > 8000) {
    s_last_flood = t;
    s_flood_score = 100;
    sc_out("A2,%lu,BEACON_FLOOD,%u\n", (unsigned long)t, fresh);
  }
}

void sd_probe_resp(const uint8_t *bssid, bool requested, uint32_t t) {
  if (requested)
    return;
  s_karma_score = 100;
  sc_out("A2,%lu,KARMA,%02x:%02x:%02x:%02x:%02x:%02x\n", (unsigned long)t,
         bssid[0], bssid[1], bssid[2], bssid[3], bssid[4], bssid[5]);
}

void sd_decay(uint32_t t) {
  static uint32_t last;
  if (t - last < 500)
    return;
  last = t;
  if (s_flood_score)
    s_flood_score--;
  if (s_karma_score)
    s_karma_score--;
}

uint8_t sd_score(void) {
  uint8_t s = s_flood_score > s_karma_score ? s_flood_score : s_karma_score;
  return s;
}

void sd_reset(void) {
  memset(s_bcn, 0, sizeof s_bcn);
  s_flood_score = s_karma_score = 0;
}