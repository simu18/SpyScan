#pragma once

#include "ui_manager.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  PLAYBOOK_SILENCE = 0,
  PLAYBOOK_SWEEP,
  PLAYBOOK_PROVE,
  PLAYBOOK_ACCESS,
  PLAYBOOK_KILL,
  PLAYBOOK_EVIDENCE,
  PLAYBOOK_COUNT
} playbook_id_t;

typedef void (*playbook_tx_fn)(const char *cmd);

/** Return human-readable codename for a playbook ID. */
const char *playbook_name(playbook_id_t id);

/** Execute a SpyScan tactical playbook immediately (zero confirmation). */
void playbook_run(playbook_id_t id, playbook_tx_fn tx_fn, const ui_state_t *ui,
                  uint32_t now_ms);

#ifdef __cplusplus
}
#endif
