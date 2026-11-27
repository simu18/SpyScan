#include "report.h"
#include <stdio.h>

void report_emit_json(const ui_state_t *ui, uint32_t now_ms) {
    if (!ui) return;
    printf("I,%lu,REPORT_JSON,{\"t_ms\":%lu,\"optical\":{\"locked\":%d,\"range_cm\":%.1f,"
           "\"peak\":%d},\"wifi\":{\"ch\":%u,\"rssi\":%d,\"ftm_cm\":%u},"
           "\"subghz\":{\"freq_khz\":%lu,\"rssi\":%d},\"ble\":{\"tags\":%u,\"dist_cm\":%u},"
           "\"ir\":{\"class\":\"%s\",\"freq\":%lu},\"hostile\":{\"score\":%lu,\"flagged\":%d}}\n",
           (unsigned long)now_ms, (unsigned long)now_ms,
           ui->optical.lens_locked ? 1 : 0,
           ui->optical.range_cm,
           ui->optical.peak_val,
           (unsigned)ui->coproc.wifi.ch,
           (int)ui->coproc.wifi.rssi,
           (unsigned)ui->boss.ftm_dist_cm,
           (unsigned long)ui->coproc.subghz.freq_khz,
           (int)ui->coproc.subghz.rssi_inst,
           (unsigned)ui->coproc.ble.tag_count,
           (unsigned)ui->coproc.ble.distance_cm,
           ui->boss.ir_class[0] ? ui->boss.ir_class : "idle",
           (unsigned long)ui->boss.ir_freq,
           (unsigned long)ui->boss.hostile_score,
           ui->boss.hostile_flagged ? 1 : 0);
}

void report_export_bundle(const ui_state_t *ui, uint32_t now_ms) {
    report_emit_json(ui, now_ms);
    printf("I,%lu,EXPORT,json=1,pcapng=1,hc22000=1\n", (unsigned long)now_ms);
}
