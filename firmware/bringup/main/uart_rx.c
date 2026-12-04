#include "uart_rx.h"
#include <stdio.h>
#include <string.h>

static void mark_online(ui_state_t *ui, uint32_t now_ms,
                        uart_rx_stats_t *stats, char type_ch) {
    ui->coproc.coprocessor_online = true;
    ui->coproc.last_rx_ms = now_ms;
    if (stats) {
        stats->packet_count++;
        if (!stats->pin_locked) {
            stats->pin_locked = true;
            printf("I,%lu,COPROC_LOCKED,rx_pin=%d,type=%c\n",
                   (unsigned long)now_ms, stats->active_rx_pin, type_ch);
        }
    }
}

bool uart_rx_parse_line(const char *line, ui_state_t *ui, uint32_t now_ms,
                        uart_rx_stats_t *stats) {
    if (!line || !line[0] || !ui) return false;

    switch (line[0]) {
        case 'R':
        case 'Y':
        case 'Z':
        case 'U':
        case 'J':
        case 'N':
        case 'T':
        case 'D':
        case 'O':
            ui_manager_feed_record(ui, line);
            return true;
        case 'A':
            if (line[1] == '2' && line[2] == ',') {
                ui->room_cameras++;
            }
            if (strstr(line, "BEACON_FLOOD")) {
                ui_hostile_flag("BEACON_FLOOD");
            } else if (strstr(line, "KARMA")) {
                ui_hostile_flag("KARMA");
            } else if (strstr(line, "DEAUTH_STORM")) {
                ui_hostile_flag("DEAUTH_STORM");
            } else if (strstr(line, "SPOOF")) {
                ui_hostile_flag("SPOOF");
            }
            ui_manager_feed_record(ui, line);
            break;
        case 'I':
            if (strstr(line, "hostile_score")) {
                unsigned score = 0;
                const char *p = strstr(line, "hostile_score,");
                if (p && sscanf(p, "hostile_score,%u", &score) == 1) {
                    ui_set_hostile_score(score);
                    return true;
                }
            }
            return false;
        default:
            break;
    }

    if (line[0] == 'B' && line[1] == ',') {
        unsigned long t_ms = 0, tx_b = 0, tx_n = 0, rx_b = 0, rx_n = 0;
        int ch = 0, rssi = 0;
        char mac_str[24] = {0}, role = '?';
        if (sscanf(line, "B,%lu,%d,%23[^,],%lu,%lu,%lu,%lu,%d,%c",
                   &t_ms, &ch, mac_str, &tx_b, &tx_n, &rx_b, &rx_n, &rssi, &role) >= 8) {
            /* Track distinct devices seen for THE ROOM */
            static uint32_t s_seen_hash[64];
            static int s_seen_n = 0;
            uint32_t h = 2166136261u;
            for (int i = 0; mac_str[i]; i++) h = (h ^ (uint8_t)mac_str[i]) * 16777619u;
            bool found = false;
            for (int i = 0; i < s_seen_n; i++) {
                if (s_seen_hash[i] == h) { found = true; break; }
            }
            if (!found && s_seen_n < 64) {
                s_seen_hash[s_seen_n++] = h;
                ui->room_devices = (uint16_t)s_seen_n;
            }
            static uint32_t s_last_stream_ms = 0;
            bool streaming_now = (tx_b > 2000);
            if (streaming_now) s_last_stream_ms = now_ms;
            if (streaming_now || (now_ms - s_last_stream_ms > 5000)) {
                ui->coproc.wifi.ch = (uint8_t)ch;
                if (rssi != 0) {
                    int last_rssi = ui->coproc.wifi.rssi;
                    ui->coproc.wifi.rssi = (int8_t)rssi;
                    if (last_rssi != 0 && last_rssi != -95) {
                        ui->coproc.wifi.trend_slope = (int8_t)(rssi - last_rssi);
                    }
                }
                ui->coproc.wifi.tx_kbps = (uint16_t)(tx_b * 8 / 100);
                ui->coproc.wifi.is_streaming = streaming_now ? 1 : 0;
                unsigned int m[6];
                if (sscanf(mac_str, "%x:%x:%x:%x:%x:%x",
                           &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6) {
                    for (int k = 0; k < 6; ++k) ui->coproc.wifi.mac[k] = (uint8_t)m[k];
                }
            }
            mark_online(ui, now_ms, stats, 'B');
            return true;
        }
    } else if (line[0] == 'S' && line[1] == ',') {
        unsigned long t_ms = 0, freq_khz = 0;
        int rssi_inst = 0, rssi_mean = 0, rssi_peak = 0, var_x10 = 0, duty = 0, threat = 0;
        char threat_label[32] = {0};
        if (sscanf(line, "S,%lu,%lu,%d,%d,%d,%d,%d,%d,%31s",
                   &t_ms, &freq_khz, &rssi_inst, &rssi_mean, &rssi_peak,
                   &var_x10, &duty, &threat, threat_label) >= 8) {
            ui->coproc.subghz.freq_khz = freq_khz;
            ui->coproc.subghz.rssi_inst = (int8_t)rssi_inst;
            ui->coproc.subghz.rssi_peak = (int8_t)rssi_peak;
            ui->coproc.subghz.duty_pct = (uint8_t)duty;
            ui->coproc.subghz.var_x10 = (uint8_t)var_x10;
            ui->coproc.subghz.threat_code = (uint8_t)threat;
            for (int k = 0; k < 7; ++k) {
                ui->coproc.subghz_history[k] = ui->coproc.subghz_history[k + 1];
            }
            ui->coproc.subghz_history[7] = (int8_t)rssi_inst;
            mark_online(ui, now_ms, stats, 'S');
            return true;
        }
    } else if (line[0] == 'A' && line[1] == ',') {
        unsigned long t_ms = 0;
        int ch = 0, rssi = 0;
        char mac_str[24] = {0}, ssid[34] = {0};
        if (sscanf(line, "A,%lu,%d,%23[^,],%d,%33s",
                   &t_ms, &ch, mac_str, &rssi, ssid) >= 4) {
            ui->coproc.wifi.ch = (uint8_t)ch;
            ui->coproc.wifi.rssi = (int8_t)rssi;
            unsigned int m[6];
            if (sscanf(mac_str, "%x:%x:%x:%x:%x:%x",
                       &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6) {
                for (int k = 0; k < 6; ++k) ui->coproc.wifi.mac[k] = (uint8_t)m[k];
            }
            mark_online(ui, now_ms, stats, 'A');
            return true;
        }
    } else if (line[0] == 'L' && line[1] == ',') {
        int cnt = 0, type = 0, rssi = 0, dist = 0;
        if (sscanf(line, "L,%d,%d,%d,%d", &cnt, &type, &rssi, &dist) >= 4) {
            ui->coproc.ble.tag_count = (uint8_t)cnt;
            ui->coproc.ble.nearest_type = (uint8_t)type;
            ui->coproc.ble.nearest_rssi = (int8_t)rssi;
            ui->coproc.ble.distance_cm = (uint16_t)dist;
            mark_online(ui, now_ms, stats, 'L');
            return true;
        }
    } else if (line[0] == 'W' && line[1] == ',') {
        int b[20] = {0};
        if (sscanf(line, "W,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d",
                   &b[0], &b[1], &b[2], &b[3], &b[4], &b[5], &b[6], &b[7], &b[8], &b[9],
                   &b[10], &b[11], &b[12], &b[13], &b[14], &b[15], &b[16], &b[17], &b[18], &b[19]) == 20) {
            for (int i = 0; i < 20; i++) {
                if (b[i] < -127) b[i] = -127;
                if (b[i] > 0) b[i] = 0;
                ui->spectrum_bins[i] = (int8_t)b[i];
            }
            ui->spectrum_seq++;
            mark_online(ui, now_ms, stats, 'W');
            return true;
        }
    } else if (strncmp(line, "TXOK,", 5) == 0) {
        ui->tx_count++;
        ui->tx_led_until_ms = now_ms + 80;
        mark_online(ui, now_ms, stats, 'X');
        return true;
    } else if (strncmp(line, "TXERR,", 6) == 0) {
        ui->tx_err_count++;
        ui_show_banner(ui, line, OSD_COLOR_RED);
        mark_online(ui, now_ms, stats, 'E');
        return true;
    } else if (line[0] == 'H' && line[1] == ',') {
        mark_online(ui, now_ms, stats, 'H');
        return true;
    }

    return false;
}
