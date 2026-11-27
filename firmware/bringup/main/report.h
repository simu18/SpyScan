#pragma once
#include "ui_manager.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** M52: Emit JSON summary of current sensor & hostile state over serial. */
void report_emit_json(const ui_state_t *ui, uint32_t now_ms);

/** M52: Emit EXPORT bundle marker + JSON summary for host capture tools. */
void report_export_bundle(const ui_state_t *ui, uint32_t now_ms);

#ifdef __cplusplus
}
#endif
