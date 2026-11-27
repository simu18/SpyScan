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

/** M02: NIR emitter bright-spot detection in ambient/dark frame. */
bool optical_nir_detect(const uint8_t *y_frame, int w, int h, uint8_t thr,
                        uint32_t *out_area, int *out_cx, int *out_cy);

/** M03: Retro-spot area calibration and inverse-sqrt range estimation. */
void optical_calibrate(uint32_t ref_area_px, float ref_dist_cm);
float optical_range_cm(uint32_t area_px);

/** M06: 100 kHz LEDC strobe + rolling-shutter band-phase measurement. */
void optical_rolling_shutter_measure(int strobe_gpio, float *out_phase_deg,
                                     float *out_err_cm);

#ifdef __cplusplus
}
#endif
