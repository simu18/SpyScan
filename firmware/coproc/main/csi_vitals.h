#pragma once
#include <stdbool.h>
#include <stdint.h>

void csi_vitals_init(void);
#pragma once
#include <stdbool.h>
#include <stdint.h>

void csi_vitals_init(void);
void vitals_feed(float amp);
void vitals_analyse(void);
void vitals_on(bool on);
bool vitals_enabled(void);