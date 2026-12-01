#include "playbook.h"
#include "ir_probe.h"
#include "report.h"
#include <stdio.h>

static const char *s_names[PLAYBOOK_COUNT] = {
    "SILENCE", "SWEEP", "PROVE", "ACCESS", "KILL", "EVIDENCE",
};

const char *playbook_name(playbook_id_t id) {
  if (id < 0 || id >= PLAYBOOK_COUNT) {
    return "UNKNOWN";
  }
  return s_names[id];
}

void playbook_run(playbook_id_t id, playbook_tx_fn tx_fn, const ui_state_t *ui,
                  uint32_t now_ms) {
  printf("I,%lu,playbook,start,%s\n", (unsigned long)now_ms,
         playbook_name(id));

  switch (id) {
  case PLAYBOOK_SILENCE:
    if (tx_fn) {
      tx_fn("subghz jam on\n");
      tx_fn("atk deauth ff:ff:ff:ff:ff:ff all 8 0x07\n");
    }
    ir_jam_run(80, NULL, NULL);
    break;

  case PLAYBOOK_SWEEP:
    if (tx_fn) {
      tx_fn("hop 300\n");
      tx_fn("hunt on\n");
      tx_fn("ble scan on\n");
      tx_fn("sx1278 sweep\n");
    }
    break;

  case PLAYBOOK_PROVE:
    if (tx_fn) {
      tx_fn("vitals on\n");
    }
    if (ui) {
      report_emit_json(ui, now_ms);
    }
    break;

  case PLAYBOOK_ACCESS:
    if (tx_fn) {
      tx_fn("karma on\n");
      tx_fn("cap start\n");
    }
    break;

  case PLAYBOOK_KILL:
    if (tx_fn) {
      tx_fn("subghz jam on\n");
      tx_fn("atk deauth ff:ff:ff:ff:ff:ff all 8 0x07\n");
    }
    ir_jam_run(80, NULL, NULL);
    break;

  case PLAYBOOK_EVIDENCE:
    if (tx_fn) {
      tx_fn("evidence\n");
    }
    if (ui) {
      report_export_bundle(ui, now_ms);
    }
    break;

  default:
    break;
  }
}
