#pragma once
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t ir_probe_begin(void);
esp_err_t ir_probe_run(void);
void ir_classify(void);
void ir_probe_test_pwm(uint32_t freq_hz, uint32_t duty_pct);
esp_err_t ir_jam_run(uint32_t preroll_ms, uint32_t *out_base_area,
                     uint32_t *out_jam_area);

#ifdef __cplusplus
}
#endif
