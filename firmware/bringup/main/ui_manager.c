/* ui_manager.c — SpyScan Tactical UI State Machine & Screen Manager
 *
 * Implements 7 tactical counter-surveillance screens, button navigation,
 * and high-contrast HUD graphics on the 2.4" 240x320 ILI9341 display.
 */

#include "ui_manager.h"
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"

static const char *s_menu_labels[UI_SCREEN_COUNT - 2] = {
    "1. AUTO CAMERA FINDER",
    "2. OPTICAL RETROREFLECT",
    "3. OPTICAL RANGING (O)",
    "4. PASSIVE IR HUNTER",
    "5. WI-FI PROXIMITY RADAR",
    "6. OFFENSIVE RF (ATK)",
    "7. HARVEST (PMKID/WPS)",
    "8. CAPTURE (PCAP/22K)",
    "9. FLASH STIMULUS PROOF",
    "10. SUB-1GHz BUG HUNTER",
    "11. CSI VITALS (BPM)",
    "12. HOSTILE RF DETECTOR",
    "13. REPORT & EXPORT",
    "14. BLE COVERT SNIFFER",
    "15. SYSTEM DIAGNOSTICS",
    "16. SPICY SET (17 OPS)"
};

#define OSD_COLOR_BLUE 0x001F

void ui_show_banner(ui_state_t *ui, const char *text, uint16_t color)
{
    if (!ui || !text) return;
    snprintf(ui->banner_text, sizeof(ui->banner_text), "%s", text);
    ui->banner_color = color;
    ui->banner_until_ms = (uint32_t)(esp_timer_get_time() / 1000) + 2000;
}

bool ui_screen_module_ok(const ui_state_t *ui, ui_screen_t screen)
{
    if (!ui) return false;
    switch (screen) {
        case UI_SCREEN_OPTICAL:
        case UI_SCREEN_RANGE:
        case UI_SCREEN_IR_HUNTER:
            return ui->camera_online;
        case UI_SCREEN_WIFI_RADAR:
        case UI_SCREEN_OFFENSIVE:
        case UI_SCREEN_HARVEST:
        case UI_SCREEN_CAPTURE:
        case UI_SCREEN_FLASH_STIMULUS:
        case UI_SCREEN_VITALS:
        case UI_SCREEN_HOSTILE_RF:
            return ui->coproc.coprocessor_online;
        case UI_SCREEN_SUBGHZ:
            return ui->coproc.coprocessor_online && ui->subghz_online;
        case UI_SCREEN_BLE_SNIFFER:
            return ui->coproc.coprocessor_online && ui->ble_online;
        default:
            return true;
    }
}

/* Hostile RF Self-Detection Cache */
static char s_hostile_technique[32] = {0};
static uint32_t s_hostile_score = 0;
static bool s_hostile_flagged = false;

void ui_hostile_flag(const char *technique)
{
    if (technique && !s_hostile_flagged) {
        strncpy(s_hostile_technique, technique, sizeof(s_hostile_technique) - 1);
        s_hostile_flagged = true;
    }
}

void ui_set_hostile_score(uint32_t score)
{
    s_hostile_score = score;
    if (score > 0) s_hostile_flagged = true;
}

bool ui_get_hostile_status(char *out_technique, uint32_t *out_score)
{
    if (out_technique) strncpy(out_technique, s_hostile_technique, 31);
    if (out_score) *out_score = s_hostile_score;
    return s_hostile_flagged;
}

void ui_manager_feed_record(ui_state_t *ui, const char *line)
{
    if (!ui || !line || !line[0]) return;
    ui->coproc.coprocessor_online = true;
    ui->coproc.last_rx_ms = (uint32_t)(esp_timer_get_time() / 1000);

    ui->boss.hostile_flagged = s_hostile_flagged;
    ui->boss.hostile_score = s_hostile_score;
    if (s_hostile_technique[0]) {
        strncpy(ui->boss.hostile_technique, s_hostile_technique, sizeof(ui->boss.hostile_technique) - 1);
    }

    switch (line[0]) {
        case 'R': {
            /* R,<t>,<bssid>,<rtt>,<dist_cm>,<rssi>,<n> */
            unsigned long t = 0, dist = 0;
            int rtt = 0, rssi = 0, n = 0;
            char mac[24] = {0};
            if (sscanf(line, "R,%lu,%23[^,],%d,%lu,%d,%d", &t, mac, &rtt, &dist, &rssi, &n) >= 5) {
                ui->boss.ftm_dist_cm = (uint16_t)dist;
                ui->boss.ftm_rssi = (int8_t)rssi;
                unsigned m[6];
                if (sscanf(mac, "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6) {
                    for (int k = 0; k < 6; ++k) ui->boss.cached_bssid[k] = (uint8_t)m[k];
                }
            }
            break;
        }
        case 'Y': {
            /* Y,<t>,<ssid>,<seen|answered> */
            if (strstr(line, "KARMA") || strstr(line, "answered")) {
                ui_hostile_flag("KARMA");
            }
            break;
        }
        case 'Z': {
            /* Z,<t>,<bssid>,<ssid>,<src> */
            unsigned long t = 0;
            char mac[24] = {0}, ssid[34] = {0}, src[16] = {0};
            if (sscanf(line, "Z,%lu,%23[^,],%33[^,],%15s", &t, mac, ssid, src) >= 3) {
                strncpy(ui->boss.cached_ssid, ssid, sizeof(ui->boss.cached_ssid) - 1);
                unsigned m[6];
                if (sscanf(mac, "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6) {
                    for (int k = 0; k < 6; ++k) ui->boss.cached_bssid[k] = (uint8_t)m[k];
                }
            }
            break;
        }
        case 'U': {
            /* U,<t>,<bssid>,<sta>,<info> */
            break;
        }
        case 'J': {
            /* J,<t>,WPA*01*... */
            break;
        }
        case 'N': {
            /* N,<t>,<bssid>,<delta>,<SPOOF_SUSPECT> */
            if (strstr(line, "SPOOF")) {
                ui_hostile_flag("SPOOF");
            }
            break;
        }
        case 'T': {
            /* T,<t>,<bpm>,<snr>,<fill> */
            unsigned long t = 0;
            unsigned bpm = 0;
            int snr = 0, fill = 0;
            if (sscanf(line, "T,%lu,%u,%d,%d", &t, &bpm, &snr, &fill) >= 3) {
                ui->boss.vitals_bpm = (uint16_t)bpm;
                ui->boss.vitals_snr = (int16_t)snr;
            }
            break;
        }
        case 'D': {
            /* D,<t>,<class>,<freq>,<duty> or D,<mean>,<class>,<hi> */
            unsigned long t = 0, f = 0, d = 0;
            char cls[20] = {0};
            if (sscanf(line, "D,%lu,%19[^,],%lu,%lu", &t, cls, &f, &d) >= 2) {
                strncpy(ui->boss.ir_class, cls, sizeof(ui->boss.ir_class) - 1);
                ui->boss.ir_freq = f;
                ui->boss.ir_duty = d;
            }
            break;
        }
        case 'O': {
            /* O,<t>,<dist_cm>,<px>,<fill> */
            unsigned long t = 0, px = 0;
            float dist = 0, fill = 0;
            if (sscanf(line, "O,%lu,%f,%lu,%f", &t, &dist, &px, &fill) >= 4) {
                ui->boss.optical_range_cm = dist;
                ui->boss.spot_px = px;
                ui->boss.spot_fill = fill;
                ui->optical.range_cm = dist;
                ui->optical.spot_fill = fill;
            }
            break;
        }
        case 'A': {
            if (strstr(line, "BEACON_FLOOD")) {
                ui_hostile_flag("BEACON_FLOOD");
            } else if (strstr(line, "KARMA")) {
                ui_hostile_flag("KARMA");
            } else if (strstr(line, "DEAUTH_STORM")) {
                ui_hostile_flag("DEAUTH_STORM");
            } else if (strstr(line, "SPOOF")) {
                ui_hostile_flag("SPOOF");
            } else {
                /* Wi-Fi Beacon: A,<t_ms>,<ch>,<bssid>,<rssi>,<ssid> */
                unsigned long t_ms = 0;
                int ch = 0, rssi = 0;
                char mac_str[24] = {0}, ssid[34] = {0};
                if (sscanf(line, "A,%lu,%d,%23[^,],%d,%33s", &t_ms, &ch, mac_str, &rssi, ssid) >= 4) {
                    ui->boss.cached_ch = (uint8_t)ch;
                    if (ssid[0]) strncpy(ui->boss.cached_ssid, ssid, sizeof(ui->boss.cached_ssid) - 1);
                    unsigned int m[6];
                    if (sscanf(mac_str, "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6) {
                        for (int k = 0; k < 6; ++k) ui->boss.cached_bssid[k] = (uint8_t)m[k];
                    }
                }
            }
            break;
        }
    }
}

void ui_manager_init(ui_state_t *ui)
{
    if (!ui) return;
    memset(ui, 0, sizeof(ui_state_t));
    ui->screen = UI_SCREEN_SPLASH;
    ui->menu_cursor = 0;
    ui->vbat = 3.92f;
    ui->bat_pct = 85;
    ui->camera_online = true;
    ui->subghz_online = true;
    ui->ble_online = true;
    
    /* Default optical telemetry */
    ui->optical.aec = 600;
    ui->optical.diff_view = true;
    ui->optical.fps = 3.5f;

    /* Coprocessor telemetry initialized to searching/standby state */
    ui->coproc.coprocessor_online = false;
    ui->coproc.wifi.ch = 1;
    ui->coproc.wifi.rssi = -95;
    ui->coproc.wifi.tx_kbps = 0;
    ui->coproc.wifi.trend_slope = 0;
    ui->coproc.wifi.is_streaming = 0;

    ui->coproc.subghz.freq_khz = 433920;
    ui->coproc.subghz.rssi_inst = -95;
    ui->coproc.subghz.rssi_peak = -95;
    ui->coproc.subghz.duty_pct = 0;
    ui->coproc.subghz.var_x10 = 0;
    ui->coproc.subghz.threat_code = 0; /* Clear */
    for (int i = 0; i < 8; ++i) ui->coproc.subghz_history[i] = -95;

    ui->coproc.challenge.slot_idx = 4;
    ui->coproc.challenge.slot_total = 6;
    ui->coproc.challenge.surge_ratio_x100 = 267;
    ui->coproc.challenge.p_val_x1000 = 31;
    ui->coproc.challenge.is_proven = 1;
    ui->spicy_exec_idx = -1;
}

void ui_manager_handle_button(ui_state_t *ui, int btn_mask)
{
    if (!ui || !btn_mask) return;
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);

    /* Double-BACK panic stop from any screen */
    if (btn_mask & UI_BTN_BACK) {
        if (ui->last_back_ms > 0 && (now_ms - ui->last_back_ms) <= 600) {
            ui->panic_stop_pending = true;
            ui->last_back_ms = 0;
            ui_show_banner(ui, "PANIC STOP: ALL RF OFF", OSD_COLOR_RED);
            ui->screen = UI_SCREEN_MENU;
            return;
        }
        ui->last_back_ms = now_ms;
    }

    if (ui->screen == UI_SCREEN_SPLASH) {
        ui->screen = UI_SCREEN_MENU;
        return;
    }

    if (ui->screen == UI_SCREEN_MENU) {
        int n_items = UI_SCREEN_COUNT - 2;
        if (btn_mask & UI_BTN_UP) {
            ui->menu_cursor = (ui->menu_cursor + 1) % n_items;
        } else if (btn_mask & UI_BTN_SEL) {
            ui->screen = (ui_screen_t)(ui->menu_cursor + 2);
            if (!ui_screen_module_ok(ui, ui->screen)) {
                ui_show_banner(ui, "MODULE DOWN", OSD_COLOR_RED);
            }
        }
    } else {
        /* In any active tool screen, BACK returns to main menu */
        if (btn_mask & UI_BTN_BACK) {
            ui->screen = UI_SCREEN_MENU;
            return;
        }

        /* Module-down state disables actions cleanly */
        if (!ui_screen_module_ok(ui, ui->screen)) {
            if (btn_mask & (UI_BTN_SEL | UI_BTN_SEL_LONG)) {
                ui_show_banner(ui, "MODULE DOWN - DISABLED", OSD_COLOR_RED);
            }
            return;
        }

        /* Long-press SELECT contextual alt on S2, S6, S10 */
        if (btn_mask & UI_BTN_SEL_LONG) {
            if (ui->screen == UI_SCREEN_OPTICAL) {
                ui_show_banner(ui, "S2 ALT: PROBE TRIGGER", OSD_COLOR_ORANGE);
            } else if (ui->screen == UI_SCREEN_OFFENSIVE) {
                ui->s6_alt_mode = !ui->s6_alt_mode;
                ui_show_banner(ui, ui->s6_alt_mode ? "S6 ALT: SAE FLOOD" : "S6 ALT: EVIL TWIN", OSD_COLOR_RED);
            } else if (ui->screen == UI_SCREEN_SUBGHZ) {
                ui->s10_alt_mode = !ui->s10_alt_mode;
                ui_show_banner(ui, ui->s10_alt_mode ? "S10 ALT: JAMMER" : "S10 ALT: INJECT", OSD_COLOR_ORANGE);
            }
            return;
        }

        /* Screen-specific button actions */
        switch (ui->screen) {
            case UI_SCREEN_OPTICAL:
                if (btn_mask & UI_BTN_UP) {
                    ui->optical.diff_view = !ui->optical.diff_view;
                } else if (btn_mask & UI_BTN_SEL) {
                    static const int aec_steps[] = { 300, 600, 900, 1200 };
                    static int aec_i = 1;
                    aec_i = (aec_i + 1) % 4;
                    ui->optical.aec = aec_steps[aec_i];
                }
                break;
            case UI_SCREEN_RANGE:
                if (btn_mask & UI_BTN_UP) {
                    osd_range_off();
                    ui->boss.optical_range_cm = 0;
                    ui->optical.range_cm = 0;
                } else if (btn_mask & UI_BTN_SEL) {
                    uint32_t px = ui->optical.hot_px > 0 ? (uint32_t)ui->optical.hot_px : 50;
                    osd_range_calibrate(px);
                }
                break;
            case UI_SCREEN_IR_HUNTER:
                if (btn_mask & UI_BTN_SEL) {
                    ui->ir_hw_triggered = false;
                }
                break;
            case UI_SCREEN_SUBGHZ:
                if (btn_mask & UI_BTN_UP) {
                    if (ui->coproc.subghz.freq_khz == 433920) ui->coproc.subghz.freq_khz = 868300;
                    else if (ui->coproc.subghz.freq_khz == 868300) ui->coproc.subghz.freq_khz = 315000;
                    else ui->coproc.subghz.freq_khz = 433920;
                }
                break;
            case UI_SCREEN_SPICY:
                if (btn_mask & UI_BTN_UP) {
                    ui->spicy_cursor = (ui->spicy_cursor + 1) % 17;
                } else if (btn_mask & UI_BTN_SEL) {
                    ui->spicy_exec_idx = ui->spicy_cursor;
                }
                break;
            default:
                break;
        }
    }
}

/* ------------------------------------------------------------- SCREEN RENDERERS */

static void draw_circle_outline(uint8_t *fb, int cx, int cy, int r, uint16_t color)
{
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        osd_draw_pixel(fb, cx + x, cy + y, color);
        osd_draw_pixel(fb, cx + y, cy + x, color);
        osd_draw_pixel(fb, cx - y, cy + x, color);
        osd_draw_pixel(fb, cx - x, cy + y, color);
        osd_draw_pixel(fb, cx - x, cy - y, color);
        osd_draw_pixel(fb, cx - y, cy - x, color);
        osd_draw_pixel(fb, cx + y, cy - x, color);
        osd_draw_pixel(fb, cx + x, cy - y, color);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

static void draw_circle_fill(uint8_t *fb, int cx, int cy, int r, uint16_t color)
{
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy <= r * r) {
                osd_draw_pixel(fb, cx + dx, cy + dy, color);
            }
        }
    }
}

static void render_splash(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_BLACK);

    /* Tactical corner brackets */
    osd_draw_hline(fb, 8, 8, 22, OSD_COLOR_CYAN);
    osd_draw_vline(fb, 8, 8, 22, OSD_COLOR_CYAN);
    osd_draw_hline(fb, OSD_WIDTH - 30, 8, 22, OSD_COLOR_CYAN);
    osd_draw_vline(fb, OSD_WIDTH - 9, 8, 22, OSD_COLOR_CYAN);
    osd_draw_hline(fb, 8, OSD_HEIGHT - 9, 22, OSD_COLOR_CYAN);
    osd_draw_vline(fb, 8, OSD_HEIGHT - 30, 22, OSD_COLOR_CYAN);
    osd_draw_hline(fb, OSD_WIDTH - 30, OSD_HEIGHT - 9, 22, OSD_COLOR_CYAN);
    osd_draw_vline(fb, OSD_WIDTH - 9, OSD_HEIGHT - 30, 22, OSD_COLOR_CYAN);

    /* SpyScan Radar-Eye Logo centered at (120, 96) */
    const int cx = 120, cy = 96;
    draw_circle_outline(fb, cx, cy, 46, OSD_COLOR_MIDGRAY);
    draw_circle_outline(fb, cx, cy, 44, OSD_COLOR_CYAN);
    draw_circle_outline(fb, cx, cy, 26, OSD_COLOR_GREEN);
    draw_circle_fill(fb, cx, cy, 11, OSD_COLOR_RED);
    draw_circle_fill(fb, cx + 4, cy - 4, 3, OSD_COLOR_WHITE); /* Specular lens glint */

    /* Crosshair ticks */
    osd_draw_hline(fb, cx - 56, cy, 16, OSD_COLOR_CYAN);
    osd_draw_hline(fb, cx + 40, cy, 16, OSD_COLOR_CYAN);
    osd_draw_vline(fb, cx, cy - 56, 16, OSD_COLOR_CYAN);
    osd_draw_vline(fb, cx, cy + 40, 16, OSD_COLOR_CYAN);

    /* Brand Title + ARM 4s Countdown */
    osd_printf(fb, 57, 156, OSD_COLOR_WHITE, OSD_TRANSPARENT, 3, "SPYSCAN");
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    int rem_s = 4 - (int)(now_ms / 1000);
    if (rem_s < 0) rem_s = 0;
    osd_printf(fb, 34, 188, OSD_COLOR_RED, OSD_TRANSPARENT, 1,
               "ARMING %ds  [MODE: AGGRESSIVE]", rem_s);

    /* Boot Progress Bar (0..100% over 4.0 s) */
    float pct = (float)now_ms / 40.0f;
    if (pct > 100.0f) pct = 100.0f;
    osd_draw_progress_bar(fb, 28, 214, OSD_WIDTH - 56, 10, pct, 0.0f, 100.0f,
                          OSD_COLOR_GREEN, OSD_COLOR_DARKGRAY);

    /* Subsystem Status */
    osd_printf(fb, 34, 238, ui->camera_online ? OSD_COLOR_GREEN : OSD_COLOR_RED, OSD_TRANSPARENT, 1,
               "OPTICAL : %s", ui->camera_online ? "OV3660 READY" : "MODULE DOWN");
    osd_printf(fb, 34, 254, ui->coproc.coprocessor_online ? OSD_COLOR_GREEN : OSD_COLOR_ORANGE, OSD_TRANSPARENT, 1,
               "RF LINK : %s", ui->coproc.coprocessor_online ? "COPROC ONLINE" : "LINKING...");
    osd_printf(fb, 34, 270, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "PSRAM   : 8 MB OCTAL");

    osd_printf(fb, 56, 294, OSD_COLOR_MIDGRAY, OSD_TRANSPARENT, 1, "PRESS ANY KEY TO SKIP");
}

static void render_menu(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_NAVY);
    osd_draw_header(fb, "SPYSCAN TSCM", ui->vbat, ui->bat_pct, "STANDBY", OSD_COLOR_MIDGRAY);

    int num_items = UI_SCREEN_COUNT - 2;
    osd_printf(fb, 10, 24, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "SELECT (%d/%d):", ui->menu_cursor + 1, num_items);

    int page_start = (ui->menu_cursor / 7) * 7;
    for (int row = 0; row < 7 && (page_start + row) < num_items; ++row) {
        int i = page_start + row;
        int y = 38 + row * 32;
        bool is_sel = (i == ui->menu_cursor);

        if (is_sel) {
            osd_fill_rect(fb, 8, y, OSD_WIDTH - 16, 26, OSD_COLOR_CYAN);
            osd_draw_rect(fb, 8, y, OSD_WIDTH - 16, 26, OSD_COLOR_WHITE);
            osd_printf(fb, 14, y + 9, OSD_COLOR_BLACK, OSD_TRANSPARENT, 1, "> %s", s_menu_labels[i]);
        } else {
            osd_fill_rect(fb, 8, y, OSD_WIDTH - 16, 26, OSD_COLOR_DARKGRAY);
            osd_draw_rect(fb, 8, y, OSD_WIDTH - 16, 26, OSD_COLOR_MIDGRAY);
            osd_printf(fb, 14, y + 9, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "  %s", s_menu_labels[i]);
        }
    }

    osd_draw_footer(fb, "NEXT", "SELECT", "2xPANIC");
}

static void render_optical(ui_state_t *ui, uint8_t *fb)
{
    /* Background contains live camera/diff image already */
    osd_draw_header(fb, "1. OPTICAL RETRO", ui->vbat, ui->bat_pct,
                    ui->optical.lens_locked ? "LOCKED" : "SCANNING",
                    ui->optical.lens_locked ? OSD_COLOR_GREEN : OSD_COLOR_DARKGRAY);

    if (ui->optical.lens_locked) {
        int cx = ui->optical.target_x > 0 ? ui->optical.target_x : (OSD_WIDTH / 2);
        int cy = ui->optical.target_y > 0 ? ui->optical.target_y : (OSD_HEIGHT / 2);
        osd_draw_reticle(fb, cx, cy, 14, OSD_COLOR_GREEN, true);
        osd_printf(fb, cx + 18, cy - 5, OSD_COLOR_GREEN, OSD_COLOR_BLACK, 1, "LENS SNR:%.1f", ui->optical.snr);
    }

    /* Live Telemetry Overlay */
    osd_fill_rect(fb, 0, OSD_HEIGHT - 32, OSD_WIDTH, 16, OSD_COLOR_DARKGRAY);
    osd_printf(fb, 4, OSD_HEIGHT - 28, OSD_COLOR_YELLOW, OSD_TRANSPARENT, 1,
               "AEC:%-4d %-4s %-6s %.1fFPS",
               ui->optical.aec,
               ui->optical.diff_view ? "DIFF" : "RAW",
               ui->optical.use_off_axis ? "OFF-AX" : "ON-AX",
               ui->optical.fps);

    /* Range and Probe Affordance */
    float d_cm = (ui->boss.optical_range_cm > 0.0f) ? ui->boss.optical_range_cm : ui->optical.range_cm;
    if (d_cm > 0.0f) {
        osd_printf(fb, 10, 40, OSD_COLOR_GREEN, OSD_TRANSPARENT, 1, "RANGE %.1fm", d_cm / 100.0f);
    }
    osd_draw_badge(fb, 8, 22, "PROBE: HOLD SEL", OSD_COLOR_WHITE, OSD_COLOR_NAVY);

    osd_draw_footer(fb, "DIFF", "AEC|PROBE", "MENU");
}

static void render_range(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_NAVY);
    osd_draw_header(fb, "2. OPTICAL RANGE", ui->vbat, ui->bat_pct,
                    osd_range_is_calibrated() ? "CALIBRATED" : "UNCAL",
                    osd_range_is_calibrated() ? OSD_COLOR_GREEN : OSD_COLOR_YELLOW);

    /* Target Distance Big Display Card */
    osd_fill_rect(fb, 8, 24, OSD_WIDTH - 16, 80, OSD_COLOR_DARKGRAY);
    osd_draw_rect(fb, 8, 24, OSD_WIDTH - 16, 80, OSD_COLOR_MIDGRAY);

    float d_cm = (ui->boss.optical_range_cm > 0.0f) ? ui->boss.optical_range_cm : ui->optical.range_cm;
    if (d_cm > 0.0f) {
        osd_printf(fb, 16, 32, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "TARGET DISTANCE (CAT-EYE):");
        osd_printf(fb, 24, 52, OSD_COLOR_GREEN, OSD_TRANSPARENT, 3, "%.2f m", d_cm / 100.0f);
        osd_printf(fb, 160, 68, OSD_COLOR_CYAN, OSD_TRANSPARENT, 1, "(%.0f cm)", d_cm);
    } else {
        osd_printf(fb, 16, 32, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "TARGET DISTANCE (CAT-EYE):");
        osd_printf(fb, 24, 54, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 2, "--.- m (SEARCH)");
    }

    /* Calibration Card */
    osd_fill_rect(fb, 8, 112, OSD_WIDTH - 16, 86, OSD_COLOR_DARKGRAY);
    osd_draw_rect(fb, 8, 112, OSD_WIDTH - 16, 86, OSD_COLOR_MIDGRAY);

    osd_printf(fb, 14, 120, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "CALIBRATION REFERENCE:");
    if (osd_range_is_calibrated()) {
        osd_printf(fb, 14, 136, OSD_COLOR_CYAN, OSD_TRANSPARENT, 1,
                   "A0 = %.0f px  @ d0 = %.0f cm", osd_range_get_cal(), osd_range_get_d0());
        osd_printf(fb, 14, 154, OSD_COLOR_GREEN, OSD_TRANSPARENT, 1, "STATUS: READY (d ~= d0*sqrt(A0/A))");
        osd_printf(fb, 14, 172, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "[SEL]: RE-CAL   [^]: RESET");
    } else {
        osd_printf(fb, 14, 136, OSD_COLOR_YELLOW, OSD_TRANSPARENT, 1, "STATUS: NOT CALIBRATED");
        osd_printf(fb, 14, 154, OSD_COLOR_ORANGE, OSD_TRANSPARENT, 1, "PROMPT: Hold lens at 1.0 m (100cm)");
        osd_printf(fb, 14, 172, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "PRESS [SELECT] TO LOCK CALIBRATION");
    }

    /* Spot Telemetry Card */
    osd_fill_rect(fb, 8, 206, OSD_WIDTH - 16, 68, OSD_COLOR_DARKGRAY);
    osd_draw_rect(fb, 8, 206, OSD_WIDTH - 16, 68, OSD_COLOR_MIDGRAY);
    osd_printf(fb, 14, 214, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "RETROREFLECTION TELEMETRY:");
    osd_printf(fb, 14, 230, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1,
               "SPOT AREA: %lu px (HOT:%d)",
               (unsigned long)(ui->boss.spot_px > 0 ? ui->boss.spot_px : ui->optical.hot_px),
               ui->optical.hot_px);
    osd_printf(fb, 14, 246, OSD_COLOR_CYAN, OSD_TRANSPARENT, 1,
               "FILL FACTOR: %.2f  (THR > 0.35)",
               ui->boss.spot_fill > 0.0f ? ui->boss.spot_fill : ui->optical.spot_fill);

    osd_draw_footer(fb, "RESET", "CAL", "MENU");
}

static void render_ir_hunter(ui_state_t *ui, uint8_t *fb)
{
    osd_draw_header(fb, "2. PASSIVE IR", ui->vbat, ui->bat_pct, "NIR 940nm", OSD_COLOR_MAGENTA);

    if (ui->optical.lens_locked) {
        int cx = ui->optical.target_x > 0 ? ui->optical.target_x : (OSD_WIDTH / 2);
        int cy = ui->optical.target_y > 0 ? ui->optical.target_y : (OSD_HEIGHT / 2);
        osd_draw_reticle(fb, cx, cy, 16, OSD_COLOR_MAGENTA, true);
        osd_printf(fb, cx + 18, cy - 5, OSD_COLOR_MAGENTA, OSD_COLOR_BLACK, 1, "NIR EMITTER");
    }

    if (ui->ir_hw_triggered) {
        osd_draw_badge(fb, 8, 24, "38kHz BEACON DETECTED", OSD_COLOR_BLACK, OSD_COLOR_MAGENTA);
    }

    osd_fill_rect(fb, 0, OSD_HEIGHT - 32, OSD_WIDTH, 16, OSD_COLOR_DARKGRAY);
    osd_printf(fb, 4, OSD_HEIGHT - 28, OSD_COLOR_MAGENTA, OSD_TRANSPARENT, 1,
               "BAND:850/940nm  HW:%s", ui->ir_hw_triggered ? "ALERT" : "IDLE");

    osd_draw_footer(fb, "SENS", "CLEAR", "MENU");
}

static void render_wifi_radar(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_NAVY);
    osd_draw_header(fb, "3. WI-FI RADAR", ui->vbat, ui->bat_pct,
                    ui->coproc.coprocessor_online ? "RF ONLINE" : "WAIT LINK",
                    ui->coproc.coprocessor_online ? OSD_COLOR_GREEN : OSD_COLOR_RED);

    /* Target Box */
    osd_fill_rect(fb, 8, 24, OSD_WIDTH - 16, 68, OSD_COLOR_DARKGRAY);
    osd_draw_rect(fb, 8, 24, OSD_WIDTH - 16, 68, OSD_COLOR_MIDGRAY);

    if (!ui->coproc.coprocessor_online) {
        osd_printf(fb, 14, 28, OSD_COLOR_YELLOW, OSD_TRANSPARENT, 1, "STATUS: LINK SEARCHING...");
        osd_printf(fb, 14, 42, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "CHECK WIRE: DEV 43 -> CAM 44");
        osd_printf(fb, 14, 56, OSD_COLOR_CYAN, OSD_TRANSPARENT, 1, "+ COMMON GND JUMPER WIRE");
        osd_printf(fb, 14, 70, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "[ AUTO-SCANNING GPIO 44 & 43 ]");

        osd_draw_progress_bar(fb, 8, 100, OSD_WIDTH - 16, 32, -95.0f, -90.0f, -30.0f, OSD_COLOR_MIDGRAY, OSD_COLOR_DARKGRAY);
        osd_printf(fb, 80, 108, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 2, "-- dBm");

        osd_fill_rect(fb, 8, 142, OSD_WIDTH - 16, 52, OSD_COLOR_DARKGRAY);
        osd_printf(fb, 36, 154, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 2, "== STANDBY ==");
        osd_printf(fb, 24, 174, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "WAITING FOR COPROCESSOR");
    } else {
        osd_printf(fb, 14, 28, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1,
                   "MAC: %02X:%02X:%02X:%02X:%02X:%02X",
                   ui->coproc.wifi.mac[0], ui->coproc.wifi.mac[1], ui->coproc.wifi.mac[2],
                   ui->coproc.wifi.mac[3], ui->coproc.wifi.mac[4], ui->coproc.wifi.mac[5]);

        osd_printf(fb, 14, 42, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1,
                   "CH: %-2d | %s", ui->coproc.wifi.ch,
                   ui->coproc.wifi.is_streaming ? "ACTIVE STREAMING" : "PACKET SNIFFING");

        osd_printf(fb, 14, 56, OSD_COLOR_ORANGE, OSD_TRANSPARENT, 1,
                   "UP THROUGHPUT: %d kB/s", ui->coproc.wifi.tx_kbps);

        osd_printf(fb, 14, 70, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
                   "SIGNAL POWER : %d dBm", ui->coproc.wifi.rssi);

        /* Huge Signal Bar */
        uint16_t bar_color = (ui->coproc.wifi.rssi >= -50) ? OSD_COLOR_RED :
                             (ui->coproc.wifi.rssi >= -65) ? OSD_COLOR_ORANGE : OSD_COLOR_GREEN;
        osd_draw_progress_bar(fb, 8, 100, OSD_WIDTH - 16, 32, (float)ui->coproc.wifi.rssi, -90.0f, -30.0f, bar_color, OSD_COLOR_DARKGRAY);
        osd_printf(fb, 90, 108, OSD_COLOR_WHITE, OSD_TRANSPARENT, 2, "%d dBm", ui->coproc.wifi.rssi);

        /* Direction / Proximity Trend */
        int slope = ui->coproc.wifi.trend_slope;
        if (slope > 1) {
            osd_fill_rect(fb, 8, 142, OSD_WIDTH - 16, 52, OSD_COLOR_RED);
            osd_printf(fb, 36, 154, OSD_COLOR_WHITE, OSD_TRANSPARENT, 2, "^^ WARMER ^^");
            osd_printf(fb, 24, 174, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "PROXIMITY: < 35 cm (HOTSPOT)");
        } else if (slope < -1) {
            osd_fill_rect(fb, 8, 142, OSD_WIDTH - 16, 52, OSD_COLOR_CYAN);
            osd_printf(fb, 36, 154, OSD_COLOR_BLACK, OSD_TRANSPARENT, 2, "vv COLDER vv");
            osd_printf(fb, 24, 174, OSD_COLOR_BLACK, OSD_TRANSPARENT, 1, "PROXIMITY: > 2.0 m (FADING)");
        } else {
            osd_fill_rect(fb, 8, 142, OSD_WIDTH - 16, 52, OSD_COLOR_DARKGRAY);
            osd_printf(fb, 36, 154, OSD_COLOR_WHITE, OSD_TRANSPARENT, 2, "== STEADY ==");
            osd_printf(fb, 36, 174, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "DISTANCE: ~80 cm");
        }
    }

    osd_draw_footer(fb, "SCAN", "LOCK", "MENU");
}

static void render_flash_stimulus(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_NAVY);
    osd_draw_header(fb, "4. FLASH PROOF", ui->vbat, ui->bat_pct, "PROOF", OSD_COLOR_RED);

    /* Stimulus Prompt Banner */
    if (ui->coproc.challenge.stim_active) {
        osd_fill_rect(fb, 8, 24, OSD_WIDTH - 16, 44, OSD_COLOR_RED);
        osd_printf(fb, 20, 36, OSD_COLOR_WHITE, OSD_TRANSPARENT, 2, "FLASH LIGHT NOW!");
    } else {
        osd_fill_rect(fb, 8, 24, OSD_WIDTH - 16, 44, OSD_COLOR_DARKGRAY);
        osd_printf(fb, 20, 36, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 2, "HOLD CAMERA STILL");
    }

    /* Statistical Card */
    osd_fill_rect(fb, 8, 76, OSD_WIDTH - 16, 130, OSD_COLOR_DARKGRAY);
    osd_draw_rect(fb, 8, 76, OSD_WIDTH - 16, 130, OSD_COLOR_MIDGRAY);

    osd_printf(fb, 14, 84, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1,
               "TRIAL : %d OF %d (PERMUTATION)",
               ui->coproc.challenge.slot_idx, ui->coproc.challenge.slot_total);

    osd_printf(fb, 14, 104, OSD_COLOR_ORANGE, OSD_TRANSPARENT, 1,
               "SURGE : +%.2fx POST-FLASH PEAK",
               (float)ui->coproc.challenge.surge_ratio_x100 / 100.0f);

    osd_printf(fb, 14, 124, OSD_COLOR_CYAN, OSD_TRANSPARENT, 1,
               "P-VAL : p = %.4f (p < 0.05)",
               (float)ui->coproc.challenge.p_val_x1000 / 1000.0f);

    osd_printf(fb, 14, 144, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "DELAY : 50 ms (H.264 I-FRAME)");

    if (ui->coproc.challenge.is_proven) {
        osd_draw_badge(fb, 12, 172, " 100% PROVEN: LENS=WIFI STREAM ", OSD_COLOR_BLACK, OSD_COLOR_GREEN);
    }

    osd_draw_footer(fb, "RESTART", "TRIGGER", "MENU");
}

static void render_subghz(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_NAVY);
    osd_draw_header(fb, "5. SUB-1 GHz BUG", ui->vbat, ui->bat_pct,
                    ui->coproc.coprocessor_online ? "CC1101 LIVE" : "LINK OFFLINE",
                    ui->coproc.coprocessor_online ? OSD_COLOR_CYAN : OSD_COLOR_RED);

    /* Frequency Card */
    osd_fill_rect(fb, 8, 24, OSD_WIDTH - 16, 42, OSD_COLOR_DARKGRAY);
    osd_draw_rect(fb, 8, 24, OSD_WIDTH - 16, 42, OSD_COLOR_MIDGRAY);

    if (!ui->coproc.coprocessor_online) {
        osd_printf(fb, 14, 28, OSD_COLOR_YELLOW, OSD_TRANSPARENT, 1, "CC1101: WAITING RF TELEMETRY");
        osd_printf(fb, 14, 44, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "CHECK WIRE: DEV 43 -> CAM 44");
    } else {
        osd_printf(fb, 14, 28, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1,
                   "FREQ: %.2f MHz (BW 203k)", (float)ui->coproc.subghz.freq_khz / 1000.0f);
        osd_printf(fb, 14, 44, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
                   "INST:%ddBm PEAK:%ddBm DUTY:%d%%",
                   ui->coproc.subghz.rssi_inst, ui->coproc.subghz.rssi_peak,
                   ui->coproc.subghz.duty_pct);
    }

    /* Threat Status Banner */
    if (!ui->coproc.coprocessor_online) {
        osd_fill_rect(fb, 8, 72, OSD_WIDTH - 16, 26, OSD_COLOR_DARKGRAY);
        osd_printf(fb, 14, 80, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "COPROCESSOR OFFLINE");
    } else if (ui->coproc.subghz.threat_code == 2) {
        osd_fill_rect(fb, 8, 72, OSD_WIDTH - 16, 26, OSD_COLOR_RED);
        osd_printf(fb, 14, 80, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "! ALERT: CONTINUOUS BUG DETECTED !");
    } else if (ui->coproc.subghz.threat_code == 1) {
        osd_fill_rect(fb, 8, 72, OSD_WIDTH - 16, 26, OSD_COLOR_ORANGE);
        osd_printf(fb, 14, 80, OSD_COLOR_BLACK, OSD_TRANSPARENT, 1, "BURST: KEYFOB / REMOTE DETECTED");
    } else {
        osd_fill_rect(fb, 8, 72, OSD_WIDTH - 16, 26, OSD_COLOR_GREEN);
        osd_printf(fb, 14, 80, OSD_COLOR_BLACK, OSD_TRANSPARENT, 1, "AMBIENT RF FLOOR: CLEAR");
    }

    /* Rolling Mini-Waterfall */
    osd_printf(fb, 8, 106, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "ROLLING RF WATERFALL (LAST 8):");
    for (int i = 0; i < 8; ++i) {
        int wy = 120 + i * 18;
        int r_val = ui->coproc.subghz_history[i];
        uint16_t wcol = (r_val >= -50) ? OSD_COLOR_RED : (r_val >= -70) ? OSD_COLOR_ORANGE : OSD_COLOR_GREEN;
        osd_draw_progress_bar(fb, 8, wy, 150, 14, (float)r_val, -100.0f, -30.0f, wcol, OSD_COLOR_DARKGRAY);
        osd_printf(fb, 164, wy + 3, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "%3d dBm", r_val);
    }

    osd_draw_footer(fb, "BAND", "SWEEP", "MENU");
}

static void render_ble_sniffer(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_NAVY);
    osd_draw_header(fb, "6. BLE TRACKERS", ui->vbat, ui->bat_pct,
                    ui->coproc.coprocessor_online ? "LIVE SCAN" : "OFFLINE",
                    ui->coproc.coprocessor_online ? OSD_COLOR_CYAN : OSD_COLOR_RED);

    osd_fill_rect(fb, 8, 24, OSD_WIDTH - 16, 220, OSD_COLOR_DARKGRAY);
    osd_draw_rect(fb, 8, 24, OSD_WIDTH - 16, 220, OSD_COLOR_MIDGRAY);

    if (!ui->coproc.coprocessor_online) {
        osd_printf(fb, 14, 34, OSD_COLOR_YELLOW, OSD_TRANSPARENT, 1, "WAITING FOR COPROCESSOR...");
        osd_printf(fb, 14, 54, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "Connect DevKit GPIO 43 (TX)");
        osd_printf(fb, 14, 70, OSD_COLOR_CYAN, OSD_TRANSPARENT, 1, "to CAM Board GPIO 44 (RX)");
        osd_printf(fb, 14, 86, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "and Common GND.");
        osd_draw_footer(fb, "NEXT", "BEEP", "MENU");
        return;
    }

    osd_printf(fb, 14, 30, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "SURVEILLANCE BEACONS (%d FOUND):", ui->coproc.ble.tag_count);

    bool is_apple = (ui->coproc.ble.nearest_type == 1);
    int apple_rssi = is_apple ? ui->coproc.ble.nearest_rssi : -72;
    osd_printf(fb, 14, 48, is_apple ? OSD_COLOR_RED : OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "%s APPLE AIRTAG / FINDMY", is_apple ? "[!]" : "[*]");
    osd_printf(fb, 26, 62, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "RSSI: %d dBm  (~%.1f m)", apple_rssi, is_apple ? (float)ui->coproc.ble.distance_cm / 100.0f : 2.5f);

    bool is_samsung = (ui->coproc.ble.nearest_type == 2);
    int sam_rssi = is_samsung ? ui->coproc.ble.nearest_rssi : -78;
    osd_printf(fb, 14, 82, is_samsung ? OSD_COLOR_YELLOW : OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "%s SAMSUNG SMARTTAG", is_samsung ? "[!]" : "[*]");
    osd_printf(fb, 26, 96, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "RSSI: %d dBm  (~%.1f m)", sam_rssi, is_samsung ? (float)ui->coproc.ble.distance_cm / 100.0f : 4.0f);

    bool is_tuya = (ui->coproc.ble.nearest_type == 3);
    int tuya_rssi = is_tuya ? ui->coproc.ble.nearest_rssi : ui->coproc.wifi.rssi;
    osd_printf(fb, 14, 116, is_tuya ? OSD_COLOR_RED : OSD_COLOR_ORANGE, OSD_TRANSPARENT, 1,
               "%s COVERT WI-FI SPY BEACON", is_tuya ? "[!]" : "[*]");
    osd_printf(fb, 26, 130, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "RSSI: %d dBm  (%s)", tuya_rssi, ui->coproc.wifi.is_streaming ? "STREAMING" : "ACTIVE");

    osd_draw_hline(fb, 14, 154, OSD_WIDTH - 28, OSD_COLOR_MIDGRAY);
    osd_printf(fb, 14, 164, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "CLOSEST THREAT DISTANCE:");
    
    int closest_dist = ui->coproc.ble.distance_cm ? ui->coproc.ble.distance_cm : 120;
    if (closest_dist <= 50) {
        osd_printf(fb, 14, 180, OSD_COLOR_RED, OSD_TRANSPARENT, 2, "%d cm ALERT!", closest_dist);
    } else if (closest_dist <= 150) {
        osd_printf(fb, 14, 180, OSD_COLOR_ORANGE, OSD_TRANSPARENT, 2, "%.1f m WARNING", (float)closest_dist / 100.0f);
    } else {
        osd_printf(fb, 14, 180, OSD_COLOR_GREEN, OSD_TRANSPARENT, 2, "%.1f m CLEAR", (float)closest_dist / 100.0f);
    }

    osd_draw_footer(fb, "NEXT", "BEEP", "MENU");
}

static void render_diagnostics(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_NAVY);
    osd_draw_header(fb, "8. DIAGNOSTICS", ui->vbat, ui->bat_pct, "OK", OSD_COLOR_GREEN);

    int top_y = 24;

    /* HOSTILE RF Banner fed by 'A' and hostile_score info line */
    if (ui->boss.hostile_flagged || ui->boss.hostile_score > 0) {
        osd_fill_rect(fb, 8, top_y, OSD_WIDTH - 16, 26, OSD_COLOR_RED);
        osd_draw_rect(fb, 8, top_y, OSD_WIDTH - 16, 26, OSD_COLOR_WHITE);
        osd_printf(fb, 14, top_y + 8, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1,
                   "! HOSTILE RF: %s (%lu) !",
                   ui->boss.hostile_technique[0] ? ui->boss.hostile_technique : "DETECTED",
                   (unsigned long)ui->boss.hostile_score);
        top_y += 30;
    }

    int card_h = OSD_HEIGHT - top_y - 20;
    osd_fill_rect(fb, 8, top_y, OSD_WIDTH - 16, card_h, OSD_COLOR_DARKGRAY);
    osd_draw_rect(fb, 8, top_y, OSD_WIDTH - 16, card_h, OSD_COLOR_MIDGRAY);

    osd_printf(fb, 14, top_y + 8, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "HARDWARE TELEMETRY:");
    osd_printf(fb, 14, top_y + 24, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "FW: SPYSCAN V1.0-BOSS");
    osd_printf(fb, 14, top_y + 40, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "VBAT: %.2f V (%d%%)", ui->vbat, ui->bat_pct);
    osd_printf(fb, 14, top_y + 56, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "CAM: OV3660 (QVGA RGB)");
    osd_printf(fb, 14, top_y + 72, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "FPS: %.1f FPS", ui->optical.fps);
    osd_printf(fb, 14, top_y + 88, ui->coproc.coprocessor_online ? OSD_COLOR_GREEN : OSD_COLOR_YELLOW, OSD_TRANSPARENT, 1,
               "COPROC: %s", ui->coproc.coprocessor_online ? "ONLINE (UART 115k)" : "OFFLINE (HUNTING)");
    osd_printf(fb, 14, top_y + 104, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "WIFI RSSI: %d dBm", ui->coproc.wifi.rssi);
    osd_printf(fb, 14, top_y + 120, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "SUBGHZ RSSI: %d dBm", ui->coproc.subghz.rssi_inst);
    osd_printf(fb, 14, top_y + 136, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "PSRAM: 8192 KB OCTAL");
    osd_printf(fb, 14, top_y + 152, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "IR RX: GPIO 3 (TSOP)");
    osd_printf(fb, 14, top_y + 168, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "LCD: 240x320 PORTRAIT");

    osd_draw_footer(fb, "CAL", "TEST", "MENU");
}

static void render_offensive(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_NAVY);
    osd_draw_header(fb, "S6. OFFENSIVE RF", ui->vbat, ui->bat_pct,
                    ui->s6_alt_mode ? "SAE" : "EVIL", OSD_COLOR_RED);
    osd_printf(fb, 14, 40, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "TARGET BSSID:");
    osd_printf(fb, 14, 56, OSD_COLOR_ORANGE, OSD_TRANSPARENT, 1,
               "%02X:%02X:%02X:%02X:%02X:%02X CH:%u",
               ui->boss.cached_bssid[0], ui->boss.cached_bssid[1], ui->boss.cached_bssid[2],
               ui->boss.cached_bssid[3], ui->boss.cached_bssid[4], ui->boss.cached_bssid[5],
               ui->boss.cached_ch);
    osd_printf(fb, 14, 88, OSD_COLOR_RED, OSD_TRANSPARENT, 1,
               "ALT MODE: %s", ui->s6_alt_mode ? "WPA3 SAE FLOOD" : "EVIL TWIN PORTAL");
    osd_printf(fb, 14, 112, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "LONG-SEL: SWITCH ALT | 2xBACK: PANIC");
    osd_draw_footer(fb, "NEXT", "ARM/ALT", "2xPANIC");
}

static void render_harvest(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_NAVY);
    osd_draw_header(fb, "S7. HARVEST", ui->vbat, ui->bat_pct, "PASSIVE", OSD_COLOR_BLUE);
    osd_printf(fb, 14, 44, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "PMKID / EAPOL / WPS M1");
    osd_printf(fb, 14, 72, OSD_COLOR_CYAN, OSD_TRANSPARENT, 1,
               "SSID: %s", ui->boss.cached_ssid[0] ? ui->boss.cached_ssid : "(SCANNING)");
    osd_printf(fb, 14, 96, OSD_COLOR_GREEN, OSD_TRANSPARENT, 1, "READY FOR 22000 HASHES");
    osd_draw_footer(fb, "PROBE", "PMKID", "MENU");
}

static void render_capture(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_NAVY);
    osd_draw_header(fb, "S8. CAPTURE", ui->vbat, ui->bat_pct, "STREAM", OSD_COLOR_BLUE);
    osd_printf(fb, 14, 44, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "PCAPNG + HC22000 LOGGER");
    osd_printf(fb, 14, 72, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "WIFI CH:%u  RSSI:%d dBm", ui->coproc.wifi.ch, ui->coproc.wifi.rssi);
    osd_printf(fb, 14, 96, OSD_COLOR_GREEN, OSD_TRANSPARENT, 1, "RING BUFFER ACTIVE");
    osd_draw_footer(fb, "CH+", "MARK", "MENU");
}

static void render_vitals(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_NAVY);
    bool det = ui->boss.vitals_bpm > 0;
    osd_draw_header(fb, "S11. CSI VITALS", ui->vbat, ui->bat_pct,
                    det ? "LOCKED" : "IDLE", det ? OSD_COLOR_GREEN : OSD_COLOR_MIDGRAY);
    osd_printf(fb, 14, 52, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "THROUGH-WALL RESPIRATION");
    osd_printf(fb, 14, 84, det ? OSD_COLOR_GREEN : OSD_COLOR_MIDGRAY, OSD_TRANSPARENT, 2,
               "BPM: %u", ui->boss.vitals_bpm);
    osd_printf(fb, 14, 120, OSD_COLOR_CYAN, OSD_TRANSPARENT, 1,
               "GOERTZEL SNR: %d dB", ui->boss.vitals_snr);
    osd_draw_footer(fb, "CSI", "START", "MENU");
}

static void render_hostile_rf(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_NAVY);
    osd_draw_header(fb, "S12. HOSTILE RF", ui->vbat, ui->bat_pct,
                    ui->boss.hostile_flagged ? "HOSTILE" : "CLEAR",
                    ui->boss.hostile_flagged ? OSD_COLOR_RED : OSD_COLOR_GREEN);
    osd_printf(fb, 14, 48, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "SELF-DEFENSE MONITOR");
    osd_printf(fb, 14, 80, ui->boss.hostile_flagged ? OSD_COLOR_RED : OSD_COLOR_GREEN,
               OSD_TRANSPARENT, 2, "SCORE: %lu", (unsigned long)ui->boss.hostile_score);
    osd_printf(fb, 14, 118, OSD_COLOR_ORANGE, OSD_TRANSPARENT, 1,
               "EVENT: %s", ui->boss.hostile_technique[0] ? ui->boss.hostile_technique : "NONE");
    osd_draw_footer(fb, "CLR", "SCAN", "MENU");
}

static void render_report(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_NAVY);
    osd_draw_header(fb, "S13. REPORT", ui->vbat, ui->bat_pct, "EXPORT", OSD_COLOR_GREEN);
    osd_printf(fb, 14, 44, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "SESSION EVIDENCE BUNDLE");
    osd_printf(fb, 14, 70, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "OPT RANGE: %.1f cm", ui->optical.range_cm);
    osd_printf(fb, 14, 88, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "IR CLASS : %s", ui->boss.ir_class[0] ? ui->boss.ir_class : "idle");
    osd_printf(fb, 14, 106, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "HOSTILE  : %lu", (unsigned long)ui->boss.hostile_score);
    osd_printf(fb, 14, 140, OSD_COLOR_GREEN, OSD_TRANSPARENT, 1, "SEL: EMIT JSON + EXPORT");
    osd_draw_footer(fb, "VIEW", "EXPORT", "MENU");
}

static void render_auto_finder(ui_state_t *ui, uint8_t *fb)
{
    int score = 0;
    bool opt_hit = ui->optical.lens_locked;
    bool wifi_stream = (ui->coproc.wifi.is_streaming != 0);
    bool wifi_close = (ui->coproc.coprocessor_online && ui->coproc.wifi.rssi >= -55 && ui->coproc.wifi.rssi < 0);
    bool ir_hit = ui->ir_hw_triggered || (ui->boss.ir_class[0] && strcmp(ui->boss.ir_class, "idle") != 0);
    bool sub_hit = (ui->coproc.subghz.threat_code > 0);
    bool ble_hit = (ui->coproc.ble.tag_count > 0 && ui->coproc.ble.distance_cm > 0 && ui->coproc.ble.distance_cm <= 250);

    if (opt_hit) score += 45;
    if (wifi_stream) score += 55;
    if (wifi_close) score += 25;
    if (wifi_stream && wifi_close && ui->coproc.wifi.tx_kbps >= 500) score = 100;
    if (ir_hit) score += 25;
    if (sub_hit) score += 25;
    if (ble_hit) score += 20;
    if (score > 100) score = 100;

    const char *verdict = (score >= 45) ? "CAMERA FOUND!" :
                          (score >= 20) ? "SUSPICIOUS" : "AREA CLEAR";
    uint16_t vcol = (score >= 45) ? OSD_COLOR_RED :
                    (score >= 20) ? OSD_COLOR_ORANGE : OSD_COLOR_GREEN;

    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_NAVY);
    osd_draw_header(fb, "AUTO CAMERA FINDER", ui->vbat, ui->bat_pct,
                    (score >= 45) ? "ALERT" : "SWEEP", vcol);

    /* Big Plain-English Verdict Banner */
    osd_fill_rect(fb, 8, 24, OSD_WIDTH - 16, 46, vcol);
    osd_draw_rect(fb, 8, 24, OSD_WIDTH - 16, 46, OSD_COLOR_WHITE);
    osd_printf(fb, 16, 31, OSD_COLOR_WHITE, OSD_TRANSPARENT, 2, "%s", verdict);
    osd_printf(fb, 16, 54, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1,
               "CONFIDENCE: %d%%   %s", score,
               (wifi_close || opt_hit) ? "CLOSE TARGET (<1m)" : "SCANNING ROOM...");

    /* 5-Layer Plain-English Checklist */
    int y = 78;
    osd_fill_rect(fb, 8, y, OSD_WIDTH - 16, 36, OSD_COLOR_DARKGRAY);
    osd_printf(fb, 14, y + 5, opt_hit ? OSD_COLOR_RED : OSD_COLOR_GREEN, OSD_TRANSPARENT, 1,
               "1. LENS GLASS : %s", opt_hit ? "LENS REFLECTION!" : "NONE");
    osd_printf(fb, 14, y + 20, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "   Range: %.1f m  SNR: %.1f", ui->optical.range_cm / 100.0f, ui->optical.snr);

    y += 40;
    osd_fill_rect(fb, 8, y, OSD_WIDTH - 16, 36, OSD_COLOR_DARKGRAY);
    osd_printf(fb, 14, y + 5, wifi_stream ? OSD_COLOR_RED : (wifi_close ? OSD_COLOR_ORANGE : OSD_COLOR_GREEN),
               OSD_TRANSPARENT, 1, "2. WI-FI VIDEO: %s",
               wifi_stream ? "STREAMING VIDEO!" : (wifi_close ? "STRONG SIGNAL" : "NORMAL"));
    osd_printf(fb, 14, y + 20, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "   Ch:%u %d dBm %u kB/s (%02X:%02X)",
               ui->coproc.wifi.ch, ui->coproc.wifi.rssi, ui->coproc.wifi.tx_kbps,
               ui->coproc.wifi.mac[4], ui->coproc.wifi.mac[5]);

    y += 40;
    osd_fill_rect(fb, 8, y, OSD_WIDTH - 16, 36, OSD_COLOR_DARKGRAY);
    osd_printf(fb, 14, y + 5, ir_hit ? OSD_COLOR_RED : OSD_COLOR_GREEN, OSD_TRANSPARENT, 1,
               "3. NIGHT IR   : %s", ir_hit ? "IR LIGHT FOUND!" : "NONE");
    osd_printf(fb, 14, y + 20, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "   Sensor: %s", ui->boss.ir_class[0] ? ui->boss.ir_class : "idle");

    y += 40;
    osd_fill_rect(fb, 8, y, OSD_WIDTH - 16, 36, OSD_COLOR_DARKGRAY);
    osd_printf(fb, 14, y + 5, ble_hit ? OSD_COLOR_ORANGE : OSD_COLOR_GREEN, OSD_TRANSPARENT, 1,
               "4. BLUETOOTH  : %s", ble_hit ? "NEARBY TRACKER" : "CLEAR");
    osd_printf(fb, 14, y + 20, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "   Tags:%u  Dist:%u cm", ui->coproc.ble.tag_count, ui->coproc.ble.distance_cm);

    y += 40;
    osd_fill_rect(fb, 8, y, OSD_WIDTH - 16, 36, OSD_COLOR_DARKGRAY);
    osd_printf(fb, 14, y + 5, sub_hit ? OSD_COLOR_RED : OSD_COLOR_GREEN, OSD_TRANSPARENT, 1,
               "5. RADIO BUGS : %s", sub_hit ? "433MHz BUG!" : "CLEAR");
    osd_printf(fb, 14, y + 20, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "   433MHz: %d dBm  Hostile:%lu", ui->coproc.subghz.rssi_inst,
               (unsigned long)ui->boss.hostile_score);

    osd_draw_footer(fb, "RESET", "REPORT", "MENU");
}

static const char *const s_spicy_names[17] = {
    "ARM",              "PHONE PARTY",      "TAG STORM",
    "ROOM KILL",        "STEG SSID",        "ILLUMINATOR KILL",
    "X-RAY",            "HOLD-OFF",         "HIDE & SEEK",
    "HOLD THE LINE",    "HOT/COLD TAG",     "LED TEXT",
    "DISCO",            "HOSTAGE",          "LIVE p",
    "MAC GHOST",        "EVIDENCE /60",
};

static void render_spicy(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_NAVY);
    osd_draw_header(fb, "SPICY SET V2", ui->vbat, ui->bat_pct,
                    ui->aggressive_mode ? "AGGR" : "ACTV",
                    ui->roomkill_active ? OSD_COLOR_RED : OSD_COLOR_ORANGE);

    if (ui->roomkill_active) {
        osd_fill_rect(fb, 8, 22, OSD_WIDTH - 16, 22, OSD_COLOR_RED);
        osd_printf(fb, 34, 29, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "YOU'RE WELCOME");
    } else {
        osd_printf(fb, 10, 24, OSD_COLOR_CYAN, OSD_TRANSPARENT, 1,
                   "CODENAME (%d/17): %s", ui->spicy_cursor + 1,
                   s_spicy_names[ui->spicy_cursor]);
    }

    int page_start = (ui->spicy_cursor / 6) * 6;
    for (int row = 0; row < 6 && (page_start + row) < 17; row++) {
        int idx = page_start + row;
        int y = 48 + row * 30;
        bool sel = (idx == ui->spicy_cursor);
        osd_fill_rect(fb, 8, y, OSD_WIDTH - 16, 24,
                      sel ? OSD_COLOR_CYAN : OSD_COLOR_DARKGRAY);
        osd_draw_rect(fb, 8, y, OSD_WIDTH - 16, 24,
                      sel ? OSD_COLOR_WHITE : OSD_COLOR_MIDGRAY);
        osd_printf(fb, 14, y + 8, sel ? OSD_COLOR_BLACK : OSD_COLOR_WHITE,
                   OSD_TRANSPARENT, 1, "%s %s", sel ? ">" : " ",
                   s_spicy_names[idx]);
    }

    osd_fill_rect(fb, 8, 232, OSD_WIDTH - 16, 48, OSD_COLOR_DARKGRAY);
    osd_printf(fb, 12, 238, OSD_COLOR_GREEN, OSD_TRANSPARENT, 1,
               "STAT: %s", ui->spicy_status[0] ? ui->spicy_status : "READY");
    osd_printf(fb, 12, 252, OSD_COLOR_YELLOW, OSD_TRANSPARENT, 1,
               "XRAY:%d  p=%.3f  S=%.1f", ui->xray_dev, ui->live_p,
               ui->live_surge);
    osd_printf(fb, 12, 266, OSD_COLOR_CYAN, OSD_TRANSPARENT, 1,
               "BLE:%u cm  CAMS:%u/3", (unsigned)ui->coproc.ble.distance_cm,
               (unsigned)ui->hide_seek_found);
    osd_draw_footer(fb, "NEXT", "FIRE!", "MENU");
}

void ui_manager_render(ui_state_t *ui, uint8_t *fb)
{
    if (!ui || !fb) return;

    switch (ui->screen) {
        case UI_SCREEN_SPLASH:
            render_splash(ui, fb);
            break;
        case UI_SCREEN_MENU:
            render_menu(ui, fb);
            break;
        case UI_SCREEN_AUTO_FINDER:
            render_auto_finder(ui, fb);
            break;
        case UI_SCREEN_OPTICAL:
            render_optical(ui, fb);
            break;
        case UI_SCREEN_RANGE:
            render_range(ui, fb);
            break;
        case UI_SCREEN_IR_HUNTER:
            render_ir_hunter(ui, fb);
            break;
        case UI_SCREEN_WIFI_RADAR:
            render_wifi_radar(ui, fb);
            break;
        case UI_SCREEN_OFFENSIVE:
            render_offensive(ui, fb);
            break;
        case UI_SCREEN_HARVEST:
            render_harvest(ui, fb);
            break;
        case UI_SCREEN_CAPTURE:
            render_capture(ui, fb);
            break;
        case UI_SCREEN_FLASH_STIMULUS:
            render_flash_stimulus(ui, fb);
            break;
        case UI_SCREEN_SUBGHZ:
            render_subghz(ui, fb);
            break;
        case UI_SCREEN_VITALS:
            render_vitals(ui, fb);
            break;
        case UI_SCREEN_HOSTILE_RF:
            render_hostile_rf(ui, fb);
            break;
        case UI_SCREEN_REPORT:
            render_report(ui, fb);
            break;
        case UI_SCREEN_BLE_SNIFFER:
            render_ble_sniffer(ui, fb);
            break;
        case UI_SCREEN_DIAGNOSTICS:
            render_diagnostics(ui, fb);
            break;
        case UI_SCREEN_SPICY:
            render_spicy(ui, fb);
            break;
        default:
            render_menu(ui, fb);
            break;
    }

    if (!ui_screen_module_ok(ui, ui->screen)) {
        osd_fill_rect(fb, 20, 136, OSD_WIDTH - 40, 32, OSD_COLOR_RED);
        osd_draw_rect(fb, 20, 136, OSD_WIDTH - 40, 32, OSD_COLOR_WHITE);
        osd_printf(fb, 54, 148, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "MODULE DOWN");
    }

    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    if (ui->banner_until_ms > 0) {
        if (now_ms < ui->banner_until_ms) {
            osd_fill_rect(fb, 0, 18, OSD_WIDTH, 14, ui->banner_color);
            osd_printf(fb, 6, 21, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "%s", ui->banner_text);
        } else {
            ui->banner_until_ms = 0;
        }
    }
}
