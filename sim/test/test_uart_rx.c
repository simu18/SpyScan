#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "uart_rx.h"

void ui_manager_feed_record(ui_state_t *ui, const char *line) {
    if (line[0] == 'R') ui->boss.ftm_dist_cm = 85;
    if (line[0] == 'D') {
        snprintf(ui->boss.ir_class, sizeof(ui->boss.ir_class), "pwm");
        ui->boss.ir_freq = 1000;
    }
}
void ui_hostile_flag(const char *technique) { (void)technique; }
void ui_set_hostile_score(uint32_t score) { (void)score; }

int main(void) {
    ui_state_t ui;
    memset(&ui, 0, sizeof(ui));
    uart_rx_stats_t st = { .packet_count = 0, .pin_locked = false, .active_rx_pin = 44 };

    assert(uart_rx_parse_line("B,1000,6,aa:bb:cc:dd:ee:ff,4000,10,500,2,-48,S", &ui, 1000, &st));
    assert(ui.coproc.coprocessor_online);
    assert(ui.coproc.wifi.ch == 6);
    assert(ui.coproc.wifi.rssi == -48);
    assert(ui.coproc.wifi.is_streaming == 1);
    assert(st.pin_locked);

    assert(uart_rx_parse_line("S,1100,433920,-42,-60,-40,12,80,3,OOK_BURST", &ui, 1100, &st));
    assert(ui.coproc.subghz.freq_khz == 433920);
    assert(ui.coproc.subghz.rssi_inst == -42);

    assert(uart_rx_parse_line("L,2,1,-55,120", &ui, 1200, &st));
    assert(ui.coproc.ble.tag_count == 2);
    assert(ui.coproc.ble.distance_cm == 120);

    assert(uart_rx_parse_line("R,1300,1,aa:bb:cc:dd:ee:ff,85,-52", &ui, 1300, &st));
    assert(ui.boss.ftm_dist_cm == 85);

    assert(uart_rx_parse_line("D,500,pwm,1000,50", &ui, 1400, &st));
    assert(strcmp(ui.boss.ir_class, "pwm") == 0);
    assert(ui.boss.ir_freq == 1000);

    assert(!uart_rx_parse_line("", &ui, 1500, &st));
    printf("test_uart_rx: PASS (packets=%lu)\n", (unsigned long)st.packet_count);
    return 0;
}
