/*
 * camfingerprint.c — camera identification by stream periodicity and by
 * reconnect behaviour after an eviction.
 *
 * Two halves:
 *   passive — GOP cadence detector. A streaming encoder emits a large frame at
 *             a near-constant interval (I-frame period). Humans on Wi-Fi do
 * not. active  — fp_probe(): evict a client, then time its return. Cameras
 * return fast and identically every time because their firmware assumes a
 *             hostile network.
 */
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "spyscan_offense.h"
#include "spyscan_out.h"
#include "wifi_advanced.h"
#include <math.h>
#include <string.h>

#define FP_SLOTS 24
#define FP_HIST 12
#define FP_BIG 1200
#define FP_SETTLE_MS 4000
#define FP_MIN_IV 600
#define FP_MAX_IV 2500

typedef struct {
  uint8_t sta[6];
  uint8_t bssid[6];
  uint8_t ch;
  uint32_t iv[FP_HIST];
  uint8_t n;
  uint8_t head;
  int8_t score; /* 0..100 periodicity */
  uint32_t last_big;
  uint32_t kick_at;
  bool armed;
  bool saw_eapol;
  bool saw_data;
  uint8_t verdict;
  bool used;
} fp_slot_t;

static fp_slot_t s_fp[FP_SLOTS];
static inline uint32_t now_ms(void) {
  return (uint32_t)(esp_timer_get_time() / 1000);
}

static fp_slot_t *slot_get(const uint8_t *sta, bool create) {
  fp_slot_t *free_slot = NULL;
  for (int i = 0; i < FP_SLOTS; i++) {
    if (s_fp[i].used && !memcmp(s_fp[i].sta, sta, 6))
      return &s_fp[i];
    if (!s_fp[i].used && !free_slot)
      free_slot = &s_fp[i];
  }
  if (!create || !free_slot)
    return NULL;
  memset(free_slot, 0, sizeof *free_slot);
  memcpy(free_slot->sta, sta, 6);
  free_slot->used = true;
  return free_slot;
}

/* Passive: feed every large uplink frame from a station. */
void fp_note_frame(const uint8_t *sta, uint16_t len, uint32_t t) {
  fp_slot_t *s = slot_get(sta, false);
  if (!s) {
    if (len < FP_BIG)
      return;
    s = slot_get(sta, true);
    if (!s)
      return;
  }

  if (s->armed) {
    if (!s->saw_data) {
      s->saw_data = true;
      sc_out("F,%lu,%02x:%02x:%02x:%02x:%02x:%02x,%02x:%02x:%02x:%02x:%02x:%"
             "02x,%lu,data_return\n",
             (unsigned long)t, s->bssid[0], s->bssid[1], s->bssid[2],
             s->bssid[3], s->bssid[4], s->bssid[5], sta[0], sta[1], sta[2],
             sta[3], sta[4], sta[5], (unsigned long)(t - s->kick_at));
    }
  }

  if (len < FP_BIG)
    return;

  if (s->last_big == 0) {
    s->last_big = t;
    return;
  }
  uint32_t iv = t - s->last_big;
  s->last_big = t;
  if (iv < FP_MIN_IV || iv > FP_MAX_IV)
    return;

  s->iv[s->head] = iv;
  s->head = (s->head + 1) % FP_HIST;
  if (s->n < FP_HIST)
    s->n++;
  if (s->n < 5)
    return;

  float mean = 0;
  for (int i = 0; i < s->n; i++)
    mean += (float)s->iv[i];
  mean /= s->n;
  float var = 0;
  for (int i = 0; i < s->n; i++) {
    float d = s->iv[i] - mean;
    var += d * d;
  }
  float cv = sqrtf(var / s->n) / mean; /* coefficient of variation */

  int8_t score = (int8_t)(100.0f - cv * 250.0f);
  if (score < 0)
    score = 0;
  if (score > 100)
    score = 100;
  s->score = score;

  if (score >= 78 && s->n >= 8)
    sc_out("F,%lu,%02x:%02x:%02x:%02x:%02x:%02x,%02x:%02x:%02x:%02x:%02x:%02x,%"
           "u,gop_stream,score=%d,iv=%d\n",
           (unsigned long)t, s->bssid[0], s->bssid[1], s->bssid[2], s->bssid[3],
           s->bssid[4], s->bssid[5], sta[0], sta[1], sta[2], sta[3], sta[4],
           sta[5], (unsigned)mean, score, (int)mean);
}

void fp_note_eapol(const uint8_t *sta, const uint8_t *bssid, uint32_t t) {
  fp_slot_t *s = slot_get(sta, true);
  if (!s)
    return;
  memcpy(s->bssid, bssid, 6);
  if (s->armed && !s->saw_eapol) {
    s->saw_eapol = true;
    sc_out("F,%lu,%02x:%02x:%02x:%02x:%02x:%02x,%02x:%02x:%02x:%02x:%02x:%02x,%"
           "lu,rekey\n",
           (unsigned long)t, bssid[0], bssid[1], bssid[2], bssid[3], bssid[4],
           bssid[5], sta[0], sta[1], sta[2], sta[3], sta[4], sta[5],
           (unsigned long)(t - s->kick_at));
  }
}

/* Active probe: evict and start the clock. */
void fp_probe(const uint8_t *bssid, const uint8_t *sta, uint8_t ch) {
  fp_slot_t *s = slot_get(sta, true);
  if (!s)
    return;
  memcpy(s->bssid, bssid, 6);
  s->ch = ch;
  s->armed = true;
  s->saw_eapol = false;
  s->saw_data = false;
  s->verdict = 0;
  s->kick_at = now_ms();

  sc_out("F,%lu,%02x:%02x:%02x:%02x:%02x:%02x,%02x:%02x:%02x:%02x:%02x:%02x,0,"
         "probe\n",
         (unsigned long)s->kick_at, bssid[0], bssid[1], bssid[2], bssid[3],
         bssid[4], bssid[5], sta[0], sta[1], sta[2], sta[3], sta[4], sta[5]);

  off_kick(bssid, sta, 6, 0x07);
  off_kick(bssid, sta, 4, 0x02); /* wake-sleeping variant */
}

void fp_tick(uint32_t t) {
  for (int i = 0; i < FP_SLOTS; i++) {
    fp_slot_t *s = &s_fp[i];
    if (!s->used || !s->armed)
      continue;
    if ((t - s->kick_at) < FP_SETTLE_MS)
      continue;

    const char *v;
    if (s->saw_eapol)
      v = "CONFIRMED_STREAM";
    else if (s->saw_data)
      v = "PROBABLE";
    else if (s->score >= 60) { /* silent but periodic: try CSA before giving up */
      csa_herd(s->bssid, (uint8_t)((s->ch % 13) + 1), 10);
      v = "NO_RESPONSE_CSA";
    } else
      v = "NO_RESPONSE";

    sc_out("F,%lu,%02x:%02x:%02x:%02x:%02x:%02x,%02x:%02x:%02x:%02x:%02x:%02x,%"
           "lu,%s\n",
           (unsigned long)t, s->bssid[0], s->bssid[1], s->bssid[2], s->bssid[3],
           s->bssid[4], s->bssid[5], s->sta[0], s->sta[1], s->sta[2], s->sta[3],
           s->sta[4], s->sta[5], (unsigned long)(t - s->kick_at), v);

    s->armed = false;
  }
}