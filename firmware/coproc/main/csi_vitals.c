#include "csi_vitals.h"
#include <math.h>
#include <string.h>
#include "esp_timer.h"
#include "spyscan_out.h"

#define VIT_N 300 /* 30 s at 10 Hz */
static float s_vit[VIT_N];
static uint16_t s_vit_i = 0;
static uint16_t s_vit_fill = 0;
static volatile bool s_vit_on = false;

void csi_vitals_init(void) {
  s_vit_i = 0;
  s_vit_fill = 0;
  s_vit_on = false;
  memset(s_vit, 0, sizeof(s_vit));
}

void vitals_on(bool on) {
  s_vit_on = on;
  if (on) {
    s_vit_fill = 0;
    s_vit_i = 0;
  }
}

bool vitals_enabled(void) { return s_vit_on; }

void vitals_feed(float amp) {
  if (!s_vit_on)
    return;
  s_vit[s_vit_i] = amp;
  s_vit_i = (s_vit_i + 1) % VIT_N;
  if (s_vit_fill < VIT_N)
    s_vit_fill++;
}

/* Goertzel power at f Hz over the window, fs = 10 Hz. */
static float goertzel(float f) {
  float w = 2.0f * (float)M_PI * f / 10.0f;
  float coeff = 2.0f * cosf(w);
  float s1 = 0, s2 = 0;
  for (uint16_t k = 0; k < s_vit_fill; k++) {
    uint16_t idx = (s_vit_i + VIT_N - s_vit_fill + k) % VIT_N;
    float s0 = s_vit[idx] + coeff * s1 - s2;
    s2 = s1;
    s1 = s0;
  }
  return s1 * s1 + s2 * s2 - coeff * s1 * s2;
}

void vitals_analyse(void) {
  if (s_vit_fill < VIT_N)
    return;

  float mean = 0;
  for (uint16_t k = 0; k < VIT_N; k++)
    mean += s_vit[k];
  mean /= VIT_N;
  for (uint16_t k = 0; k < VIT_N; k++)
    s_vit[k] -= mean; /* DC block */

  float best_p = 0, best_f = 0, total = 0;
  for (float f = 0.10f; f <= 0.70f; f += 0.02f) {
    float p = goertzel(f);
    total += p;
    if (p > best_p) {
      best_p = p;
      best_f = f;
    }
  }
  /* Narrowband peak above the 0.1-0.7 Hz band noise floor. */
  float snr = best_p / (total / 31.0f + 1e-9f);

  if (snr > 4.0f && best_f > 0.13f && best_f < 0.45f) {
    sc_out("T,%lu,%u,%d,%d\n", (unsigned long)(esp_timer_get_time() / 1000),
           (unsigned)(best_f * 60.0f), (int)snr, (int)s_vit_fill);
  } else {
    sc_out("T,%lu,0,0,%d\n", (unsigned long)(esp_timer_get_time() / 1000),
           (int)s_vit_fill);
  }
}
