#pragma once
#include <stdbool.h>
#include <stdint.h>
bool ble_up(void);
void ble_down(void);
void ble_flood(uint16_t rounds);