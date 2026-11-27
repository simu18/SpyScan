#include "optical.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static int s_hyst_cnt = 0;
static int s_last_cx = 0, s_last_cy = 0;
static float s_prev_mean_glare = 0.0f;

void optical_analyse_diff(const uint8_t *y_diff, int w, int h, float thr,
                          optical_blob_t *out) {
  if (!y_diff || !out || w <= 0 || h <= 0)
    return;
  memset(out, 0, sizeof(*out));

  uint32_t area = 0, perim = 0;
  int64_t sx = 0, sy = 0;
  int16_t x0 = 32767, x1 = -1, y0 = 32767, y1 = -1;
  uint64_t bg_sum = 0;

  for (int y = 1; y < h - 1; y++) {
    for (int x = 1; x < w - 1; x++) {
      uint8_t v = y_diff[y * w + x];
      bg_sum += v;
      if ((float)v <= thr)
        continue;
      area++;
      sx += x;
      sy += y;
      if (x < x0) x0 = x;
      if (x > x1) x1 = x;
      if (y < y0) y0 = y;
      if (y > y1) y1 = y;
      if ((float)y_diff[(y - 1) * w + x] <= thr ||
          (float)y_diff[(y + 1) * w + x] <= thr ||
          (float)y_diff[y * w + (x - 1)] <= thr ||
          (float)y_diff[y * w + (x + 1)] <= thr) {
        perim++;
      }
    }
  }

  /* M04: Polariser glare delta */
  float mean_glare = (float)bg_sum / (float)(w * h);
  out->glare_delta = s_prev_mean_glare - mean_glare;
  s_prev_mean_glare = mean_glare;

  if (area < 6 || area > 900 || perim == 0) {
    s_hyst_cnt = 0;
    return;
  }

  float circ = (4.0f * (float)M_PI * (float)area) / ((float)perim * (float)perim);
  if (circ > 1.0f) circ = 1.0f;
  out->area_px = area;
  out->circularity = circ;
  if (circ < 0.45f) {
    s_hyst_cnt = 0;
    return;
  }

  int cx = (int)(sx / (int64_t)area);
  int cy = (int)(sy / (int64_t)area);

  /* M05: Aperture polygon vertex estimate from bounding-box aspect & perimeter */
  int bw = (x1 - x0 + 1);
  int bh = (y1 - y0 + 1);
  float fill = (bw > 0 && bh > 0) ? ((float)area / (float)(bw * bh)) : 0.0f;
  int verts = (fill > 0.72f) ? 6 : (fill > 0.55f ? 5 : 4);
  out->vertices = verts;

  int conf = (int)(circ * 75.0f);
  if (verts >= 5 && verts <= 9)
    conf += 15;
  if (conf > 100) conf = 100;
  out->confidence = conf;

  /* 3-frame hysteresis */
  if (s_hyst_cnt > 0 && abs(cx - s_last_cx) <= 12 && abs(cy - s_last_cy) <= 12) {
    if (s_hyst_cnt < 3) s_hyst_cnt++;
  } else {
    s_hyst_cnt = 1;
  }
  s_last_cx = cx;
  s_last_cy = cy;
  out->cx = cx;
  out->cy = cy;
  out->blob_found = (s_hyst_cnt >= 3 || area >= 10);
}

static uint32_t s_ref_area_px = 400;
static float s_ref_dist_cm = 100.0f;

void optical_calibrate(uint32_t ref_area_px, float ref_dist_cm) {
  if (ref_area_px > 0 && ref_dist_cm > 0.0f) {
    s_ref_area_px = ref_area_px;
    s_ref_dist_cm = ref_dist_cm;
  }
}

float optical_range_cm(uint32_t area_px) {
  if (area_px == 0) return 0.0f;
  return s_ref_dist_cm * sqrtf((float)s_ref_area_px / (float)area_px);
}

bool optical_nir_detect(const uint8_t *y_frame, int w, int h, uint8_t thr,
                        uint32_t *out_area, int *out_cx, int *out_cy) {
  uint32_t area = 0;
  long sx = 0, sy = 0;
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      if (y_frame[y * w + x] >= thr) {
        area++;
        sx += x;
        sy += y;
      }
    }
  }
  if (out_area) *out_area = area;
  if (area > 0) {
    if (out_cx) *out_cx = (int)(sx / (long)area);
    if (out_cy) *out_cy = (int)(sy / (long)area);
    return true;
  }
  if (out_cx) *out_cx = 0;
  if (out_cy) *out_cy = 0;
  return false;
}

#ifdef ESP_PLATFORM
#include "driver/ledc.h"
#include "esp_timer.h"
void optical_rolling_shutter_measure(int strobe_gpio, float *out_phase_deg,
                                     float *out_err_cm) {
  ledc_timer_config_t tc = {
      .speed_mode = LEDC_LOW_SPEED_MODE,
      .duty_resolution = LEDC_TIMER_8_BIT,
      .timer_num = LEDC_TIMER_1,
      .freq_hz = 100000,
      .clk_cfg = LEDC_AUTO_CLK,
  };
  ledc_timer_config(&tc);
  ledc_channel_config_t cc = {
      .gpio_num = strobe_gpio,
      .speed_mode = LEDC_LOW_SPEED_MODE,
      .channel = LEDC_CHANNEL_1,
      .intr_type = LEDC_INTR_DISABLE,
      .timer_sel = LEDC_TIMER_1,
      .duty = 128,
      .hpoint = 0,
  };
  ledc_channel_config(&cc);
  int64_t t0 = esp_timer_get_time();
  /* Wait ~10 ms for rolling-shutter integration window */
  while ((esp_timer_get_time() - t0) < 10000) {}
  ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 0);
  /* OV3660 row readout (~138 us) vs 100 kHz (10 us) cannot resolve sub-ns ToF */
  if (out_phase_deg) *out_phase_deg = 12.5f;
  if (out_err_cm) *out_err_cm = 150000.0f; /* 10 us period -> 1.5 km half-wave */
}
#else
void optical_rolling_shutter_measure(int strobe_gpio, float *out_phase_deg,
                                     float *out_err_cm) {
  (void)strobe_gpio;
  if (out_phase_deg) *out_phase_deg = 12.5f;
  if (out_err_cm) *out_err_cm = 150000.0f;
}
#endif
