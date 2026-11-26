#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Decode 24-bit EV1527/PT2262 PWM code from RMT (high_us, low_us) pairs.
 * Returns true if a valid 24-bit frame is decoded and writes it to *out_code.
 */
bool ook_decode_ev1527(const uint16_t *hi_us, const uint16_t *lo_us, size_t n_pairs,
                       uint32_t *out_code);

#ifdef __cplusplus
}
#endif
