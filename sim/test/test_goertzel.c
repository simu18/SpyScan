#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define VIT_N 300

static float goertzel(const float *buf, float f) {
  float w = 2.0f * (float)M_PI * f / 10.0f;
  float coeff = 2.0f * cosf(w);
  float s1 = 0, s2 = 0;
  for (uint16_t k = 0; k < VIT_N; k++) {
    float s0 = buf[k] + coeff * s1 - s2;
    s2 = s1;
    s1 = s0;
  }
  return s1 * s1 + s2 * s2 - coeff * s1 * s2;
}

int main(void) {
  float buf[VIT_N];
  for (int i = 0; i < VIT_N; i++) {
    buf[i] = 42.5f + 2.0f * sinf(2.0f * (float)M_PI * 0.25f * ((float)i / 10.0f));
  }
  float mean = 0;
  for (int i = 0; i < VIT_N; i++) mean += buf[i];
  mean /= VIT_N;
  for (int i = 0; i < VIT_N; i++) buf[i] -= mean;

  float best_p = 0, best_f = 0, total = 0;
  for (float f = 0.10f; f <= 0.70f; f += 0.02f) {
    float p = goertzel(buf, f);
    total += p;
    if (p > best_p) {
      best_p = p;
      best_f = f;
    }
  }
  float snr = best_p / (total / 31.0f + 1e-9f);
  unsigned bpm = (unsigned)(best_f * 60.0f + 0.5f);
  printf("test_goertzel: best_f=%.2fHz bpm=%u snr=%.1f\n", best_f, bpm, snr);
  assert(bpm >= 13 && bpm <= 17);
  assert(snr > 4.0f);
  return 0;
}
