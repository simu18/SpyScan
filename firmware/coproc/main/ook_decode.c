#include "ook_decode.h"

bool ook_decode_ev1527(const uint16_t *hi_us, const uint16_t *lo_us, size_t n_pairs,
                       uint32_t *out_code) {
  if (!hi_us || !lo_us || n_pairs < 25 || !out_code)
    return false;

  /* Locate sync pulse: short high (T) followed by long low (~31*T, i.e. lo > 12*hi and lo > 4000 us). */
  for (size_t start = 0; start + 24 < n_pairs; start++) {
    uint16_t sh = hi_us[start];
    uint16_t sl = lo_us[start];
    if (sh < 100 || sh > 1000)
      continue;
    if (sl < (uint16_t)(sh * 12) || sl < 4000)
      continue;

    uint32_t code = 0;
    bool ok = true;
    for (int b = 0; b < 24; b++) {
      uint16_t h = hi_us[start + 1 + b];
      uint16_t l = lo_us[start + 1 + b];
      if (h < 80 || l < 80) {
        ok = false;
        break;
      }
      if (h > l * 2) {
        code = (code << 1) | 1U; /* long-high / short-low -> 1 */
      } else if (l > h * 2) {
        code = (code << 1);      /* short-high / long-low -> 0 */
      } else {
        ok = false;
        break;
      }
    }
    if (ok) {
      *out_code = code;
      return true;
    }
  }
  return false;
}
