#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  bool blob_found;
  int cx;
  int cy;
  uint32_t area_px;
  float circularity;
  int vertices;
  int confidence;
  float glare_delta;
} optical_blob_t;

/** M01/M04/M05: 5x5 box blur, circularity, polygon vertex count, 3-frame hysteresis. */
void optical_analyse_diff(const uint8_t *y_diff, int w, int h, float thr,
                          optical_blob_t *out);

#ifdef __cplusplus
}
#endif
