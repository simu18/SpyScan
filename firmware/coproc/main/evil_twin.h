#pragma once
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t evil_twin_start(const char *ssid);
void evil_twin_stop(void);
bool evil_twin_active(void);

#ifdef __cplusplus
}
#endif
