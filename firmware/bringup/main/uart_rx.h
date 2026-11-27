#pragma once
#include "ui_manager.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t packet_count;
    bool     pin_locked;
    int      active_rx_pin;
} uart_rx_stats_t;

/**
 * Parse one newline-terminated coprocessor CSV record and route it into ui_state_t.
 * Returns true if the record was recognized and applied.
 */
bool uart_rx_parse_line(const char *line, ui_state_t *ui, uint32_t now_ms,
                        uart_rx_stats_t *stats);

#ifdef __cplusplus
}
#endif
