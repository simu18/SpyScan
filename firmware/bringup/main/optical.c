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
