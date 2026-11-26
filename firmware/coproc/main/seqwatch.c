#include "seqwatch.h"
#include "spyscan_out.h"
#include <string.h>

#define SEQ_SLOTS 24
typedef struct {
  uint8_t bssid[6];
  uint16_t expect;
  uint32_t last;
  uint8_t hits;
} seq_t;
static seq_t s_seq[SEQ_SLOTS];
static bool s_enabled;

void seq_enable(bool enabled) {
  s_enabled = enabled;
  seq_reset();
}

void seq_check(const uint8_t *bssid, uint16_t seq, uint32_t t) {
  if (!s_enabled) return;
  seq_t *s = NULL;
  for (int i = 0; i < SEQ_SLOTS; i++) {
    if (s_seq[i].bssid[0] && !memcmp(s_seq[i].bssid, bssid, 6)) {
      s = &s_seq[i];
      break;
    }
  }
  if (!s) {
    for (int i = 0; i < SEQ_SLOTS; i++) {
      if (!s_seq[i].bssid[0]) {
        s = &s_seq[i];
        break;
      }
    }
    if (!s)
      return;
    memset(s, 0, sizeof *s);
    memcpy(s->bssid, bssid, 6);
    s->expect = (seq + 1) & 0x0FFF;
    s->last = t;
    return;
  }

  /* Missing beacons and shared sequence counters cause ordinary gaps.
     Only a backward jump in a short interval is a useful suspicion. */
  int16_t d = (int16_t)((seq - s->expect + 0x1000) % 0x1000);
  if (d > 0x0800)
    d -= 0x1000;
  if (t - s->last > 2000) {
    s->hits = 0;
  } else if (d < -64) {
    if (++s->hits >= 2) {
      sc_out("N,%lu,%02x:%02x:%02x:%02x:%02x:%02x,%d,SPOOF_SUSPECT\n",
             (unsigned long)t, bssid[0], bssid[1], bssid[2], bssid[3], bssid[4],
             bssid[5], d);
      s->hits = 0;
    }
  } else {
    s->hits = 0;
  }
  s->expect = (seq + 1) & 0x0FFF;
  s->last = t;
}

void seq_reset(void) { memset(s_seq, 0, sizeof s_seq); }
