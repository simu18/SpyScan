#pragma once
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t ir_probe_begin(void);
esp_err_t ir_probe_run(void);
void ir_classify(void);

#ifdef __cplusplus
}
#endif
