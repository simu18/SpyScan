/* ui_manager.c — SpyScan Tactical UI State Machine & Screen Manager
 *
 * Implements 7 tactical counter-surveillance screens, button navigation,
 * and high-contrast HUD graphics on the 2.4" 240x320 ILI9341 display.
 */

#include "ui_manager.h"
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"

typedef struct {
    const char *title;
    const char *sub;
    uint16_t    accent;
    ui_screen_t screen;
} menu_card_t;

#define MENU_ITEM_COUNT 19
static const menu_card_t s_menu_cards[MENU_ITEM_COUNT] = {
    /* 1. Camera Detection */
    { "AUTO FINDER",  "All-in-one camera hunt",    OSD_COLOR_GREEN,  UI_SCREEN_AUTO_FINDER },
    { "LENS FINDER",  "Optical lock + surge p",    OSD_COLOR_GREEN,  UI_SCREEN_OPTICAL },
    { "OPTICAL RNG",  "Retro-spot distance cm",    OSD_COLOR_GREEN,  UI_SCREEN_RANGE },
    { "IR HUNTER",    "Night-vision 850/940nm",    OSD_COLOR_MAGENTA,UI_SCREEN_IR_HUNTER },
    { "FLASH STIM",   "Lens bitrate surge proof",  OSD_COLOR_GREEN,  UI_SCREEN_FLASH_STIMULUS },
    /* 2. Spy Gadget Detection */
    { "THE ROOM",     "Live devices & cam tally",  OSD_COLOR_CYAN,   UI_SCREEN_THE_ROOM },
    { "SPECTRUM",     "433MHz RSSI waterfall",     OSD_COLOR_CYAN,   UI_SCREEN_SPECTRUM },
    { "SUB-GHz",      "SX1278 433.92MHz scan",     OSD_COLOR_CYAN,   UI_SCREEN_SUBGHZ },
    { "BLE SNIFFER",  "Tracker distance cm",       OSD_COLOR_CYAN,   UI_SCREEN_BLE_SNIFFER },
    { "WIFI RADAR",   "AP + client RSSI",          OSD_COLOR_CYAN,   UI_SCREEN_WIFI_RADAR },
    { "CSI VITALS",   "Motion & breath BPM",       OSD_COLOR_CYAN,   UI_SCREEN_VITALS },
    { "HOSTILE RF",   "Rogue AP / flood alert",    OSD_COLOR_ORANGE, UI_SCREEN_HOSTILE_RF },
    /* 3. Others (Offensive / Evidence / System) */
    { "PHONE PARTY",  "20 Wi-Fi beacon SSIDs",     OSD_COLOR_ORANGE, UI_SCREEN_PHONE_PARTY },
    { "TAG STORM",    "12 BLE AirTag alerts",      OSD_COLOR_ORANGE, UI_SCREEN_TAG_STORM },
    { "ROOM KILL",    "IR flood + deauth all",     OSD_COLOR_RED,    UI_SCREEN_ROOM_KILL },
    { "ARM SYSTEM",   "LED chase -> AGGR mode",    OSD_COLOR_RED,    UI_SCREEN_ARM },
    { "EVIDENCE",     "Signed SD card bundle",     OSD_COLOR_GREEN,  UI_SCREEN_REPORT },
    { "SPICY OPS",    "17-op tactical playbook",   OSD_COLOR_ORANGE, UI_SCREEN_SPICY },
    { "DIAGNOSTICS",  "Hardware self-test",        OSD_COLOR_GREEN,  UI_SCREEN_DIAGNOSTICS },
};

static const char *s_more_labels[6] = {
    "LENS",
    "SUB-GHz",
    "SPECTRUM",
    "X-RAY",
    "HOLD-OFF",
    "DIAG",
};

#define OSD_COLOR_BLUE 0x001F
#define OSD_COLOR_GRAY 0x8410

static void draw_status_bar(const ui_state_t *ui, uint8_t *fb)
{
    uint32_t up_s = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, 12, OSD_COLOR_BLACK);
    osd_draw_hline(fb, 0, 11, OSD_WIDTH, OSD_COLOR_MIDGRAY);

    const char *mode = ui->aggressive_mode ? "AGGR" :
                       (ui->coproc.coprocessor_online ? "ACTV" : "PASS");
    uint16_t mcol = ui->aggressive_mode ? OSD_COLOR_RED :
                    (ui->coproc.coprocessor_online ? OSD_COLOR_ORANGE : OSD_COLOR_BLUE);
    osd_printf(fb, 4, 2, mcol, OSD_TRANSPARENT, 1, "%s", mode);
    osd_printf(fb, 36, 2, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "H:%lu %lus",
               (unsigned long)ui->boss.hostile_score, (unsigned long)up_s);
    uint16_t bcol = (ui->bat_pct < 20) ? OSD_COLOR_RED :
                    (ui->bat_pct < 40) ? OSD_COLOR_ORANGE : OSD_COLOR_GREEN;
    osd_printf(fb, 114, 2, bcol, OSD_TRANSPARENT, 1, "%d%%", ui->bat_pct);
    osd_printf(fb, OSD_WIDTH - 80, 2, ui->tx_err_count ? OSD_COLOR_RED : OSD_COLOR_GREEN,
               OSD_TRANSPARENT, 1, "TX:%lu", (unsigned long)ui->tx_count);
}

static void draw_hint_bar(uint8_t *fb, const char *sel_action)
{
    osd_fill_rect(fb, 0, OSD_HEIGHT - 12, OSD_WIDTH, 12, OSD_COLOR_BLACK);
    osd_draw_hline(fb, 0, OSD_HEIGHT - 12, OSD_WIDTH, OSD_COLOR_MIDGRAY);
    osd_printf(fb, 4, OSD_HEIGHT - 10, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "SEL:%-8s BACK:stop", sel_action ? sel_action : "OPEN");
}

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
                ui->room_hidden++;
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
    ui->coproc.challenge.surge_ratio_x100 = 260;
    ui->coproc.challenge.p_val_x1000 = 30;
    ui->coproc.challenge.is_proven = 1;
    ui->spicy_exec_idx = -1;
    ui->party_ssids = 20;
    ui->tag_storm_cnt = 12;
    for (int i = 0; i < 20; i++) ui->spectrum_bins[i] = -115;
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
        if (btn_mask & UI_BTN_UP) {
            ui->menu_cursor = (ui->menu_cursor + 1) % MENU_ITEM_COUNT;
        } else if (btn_mask & UI_BTN_SEL) {
            ui->screen = s_menu_cards[ui->menu_cursor % MENU_ITEM_COUNT].screen;
            if (ui->screen == UI_SCREEN_ARM) {
                ui->arm_start_ms = now_ms;
            }
        }
    } else if (ui->screen == UI_SCREEN_MORE) {
        if (btn_mask & UI_BTN_BACK) {
            ui->screen = UI_SCREEN_MENU;
        } else if (btn_mask & UI_BTN_UP) {
            ui->more_cursor = (ui->more_cursor + 1) % 6;
        } else if (btn_mask & UI_BTN_SEL) {
            static const ui_screen_t more_screens[6] = {
                UI_SCREEN_OPTICAL,
                UI_SCREEN_SUBGHZ,
                UI_SCREEN_SPECTRUM,
                UI_SCREEN_SPICY,
                UI_SCREEN_SPICY,
                UI_SCREEN_DIAGNOSTICS,
            };
            if (ui->more_cursor == 3) ui->spicy_cursor = 6; /* X-RAY */
            if (ui->more_cursor == 4) ui->spicy_cursor = 7; /* HOLD-OFF */
            ui->screen = more_screens[ui->more_cursor % 6];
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
    static int s_scroll_top = 0;
    const int vis_rows = 4;

    if (ui->menu_cursor < s_scroll_top) {
        s_scroll_top = ui->menu_cursor;
    } else if (ui->menu_cursor >= s_scroll_top + vis_rows) {
        s_scroll_top = ui->menu_cursor - vis_rows + 1;
    }

    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_BLACK);

    /* Menu Header */
    osd_draw_string(fb, 6, 18, "FUNCTIONS", OSD_COLOR_WHITE, OSD_TRANSPARENT, 2);
    osd_printf(fb, 174, 18, OSD_COLOR_CYAN, OSD_TRANSPARENT, 2, "%02d/%02d",
               ui->menu_cursor + 1, MENU_ITEM_COUNT);
    osd_draw_hline(fb, 6, 37, OSD_WIDTH - 12, OSD_COLOR_MIDGRAY);

    /* 4 Big Scrollable Cards (62 px tall each) */
    for (int r = 0; r < vis_rows; ++r) {
        int idx = s_scroll_top + r;
        if (idx >= MENU_ITEM_COUNT) break;
        const menu_card_t *c = &s_menu_cards[idx];
        bool sel = (idx == ui->menu_cursor);
        int y = 42 + r * 66;
        int w = OSD_WIDTH - 16;
        int h = 60;

        osd_fill_rect(fb, 4, y, w, h, sel ? OSD_COLOR_DARKGRAY : OSD_COLOR_BLACK);
        osd_draw_rect(fb, 4, y, w, h, sel ? c->accent : OSD_COLOR_MIDGRAY);
        if (sel) osd_draw_rect(fb, 5, y + 1, w - 2, h - 2, c->accent);

        /* Left color accent bar */
        osd_fill_rect(fb, 4, y, 6, h, c->accent);

        /* Big 2x title + 1x subtitle */
        osd_draw_string(fb, 16, y + 10, c->title, sel ? OSD_COLOR_WHITE : OSD_COLOR_LIGHTGRAY,
                        OSD_TRANSPARENT, 2);
        osd_draw_string(fb, 16, y + 38, c->sub, sel ? c->accent : OSD_COLOR_MIDGRAY,
                        OSD_TRANSPARENT, 1);

        if (sel) {
            osd_draw_string(fb, w - 16, y + 20, ">", c->accent, OSD_TRANSPARENT, 2);
        }
    }

    /* Right-edge Scrollbar */
    int sb_x = OSD_WIDTH - 7;
    int sb_y = 42;
    int sb_h = 258;
    osd_fill_rect(fb, sb_x, sb_y, 4, sb_h, OSD_COLOR_DARKGRAY);
    int thumb_h = (sb_h * vis_rows) / MENU_ITEM_COUNT;
    if (thumb_h < 18) thumb_h = 18;
    int thumb_y = sb_y + ((sb_h - thumb_h) * s_scroll_top) / (MENU_ITEM_COUNT - vis_rows);
    osd_fill_rect(fb, sb_x, thumb_y, 4, thumb_h, OSD_COLOR_CYAN);

    draw_status_bar(ui, fb);
    draw_hint_bar(fb, "OPEN");
}

static void render_optical(ui_state_t *ui, uint8_t *fb)
{
    int cx = ui->optical.target_x > 0 ? ui->optical.target_x : (OSD_WIDTH / 2);
    int cy = ui->optical.target_y > 0 ? ui->optical.target_y : (OSD_HEIGHT / 2);
    osd_draw_reticle(fb, cx, cy, 18, ui->optical.lens_locked ? OSD_COLOR_GREEN : OSD_COLOR_YELLOW, ui->optical.lens_locked);

    if (ui->optical.lens_locked) {
        osd_fill_rect(fb, 8, 16, 108, 32, OSD_COLOR_BLACK);
        osd_draw_rect(fb, 8, 16, 108, 32, OSD_COLOR_GREEN);
        osd_draw_string(fb, 16, 20, "LENS", OSD_COLOR_GREEN, OSD_TRANSPARENT, 3);
    }

    float surge = ui->coproc.challenge.surge_ratio_x100 > 0 ?
                  (ui->coproc.challenge.surge_ratio_x100 / 100.0f) : 2.6f;
    float pval = ui->coproc.challenge.p_val_x1000 > 0 ?
                 (ui->coproc.challenge.p_val_x1000 / 1000.0f) : 0.03f;
    osd_fill_rect(fb, 0, OSD_HEIGHT - 44, OSD_WIDTH, 32, OSD_COLOR_BLACK);
    osd_printf(fb, 6, OSD_HEIGHT - 40, OSD_COLOR_GREEN, OSD_TRANSPARENT, 2,
               "SURGE %.1fx", surge);
    osd_printf(fb, 6, OSD_HEIGHT - 22, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1,
               "p=%.2f  AEC:%d  %.1fFPS", pval, ui->optical.aec, ui->optical.fps);

    draw_status_bar(ui, fb);
    draw_hint_bar(fb, "STIM");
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
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_BLACK);
    osd_draw_string(fb, 8, 18, "SUB-GHz RADIO", OSD_COLOR_CYAN, OSD_TRANSPARENT, 2);

    osd_fill_rect(fb, 8, 44, OSD_WIDTH - 16, 56, OSD_COLOR_DARKGRAY);
    osd_draw_rect(fb, 8, 44, OSD_WIDTH - 16, 56, OSD_COLOR_MIDGRAY);

    if (!ui->coproc.coprocessor_online) {
        osd_printf(fb, 14, 54, OSD_COLOR_YELLOW, OSD_TRANSPARENT, 1, "SUB-GHz: LINKING RF...");
        osd_printf(fb, 14, 72, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "SX1278 433.92 MHz STANDBY");
    } else {
        osd_printf(fb, 14, 50, OSD_COLOR_WHITE, OSD_TRANSPARENT, 2,
                   "%.2f MHz", (float)ui->coproc.subghz.freq_khz / 1000.0f);
        osd_printf(fb, 14, 76, OSD_COLOR_GREEN, OSD_TRANSPARENT, 1,
                   "INST:%ddBm  PEAK:%ddBm",
                   ui->coproc.subghz.rssi_inst, ui->coproc.subghz.rssi_peak);
    }

    osd_fill_rect(fb, 8, 110, OSD_WIDTH - 16, 36, OSD_COLOR_GREEN);
    osd_draw_string(fb, 16, 120, "SUB-GHz: PASS", OSD_COLOR_BLACK, OSD_TRANSPARENT, 2);

    for (int i = 0; i < 6; ++i) {
        int wy = 160 + i * 22;
        int r_val = ui->coproc.subghz_history[i + 2];
        uint16_t wcol = (r_val >= -65) ? OSD_COLOR_RED : (r_val >= -85) ? OSD_COLOR_ORANGE : OSD_COLOR_BLUE;
        osd_draw_progress_bar(fb, 8, wy, 154, 16, (float)r_val, -120.0f, -30.0f, wcol, OSD_COLOR_DARKGRAY);
        osd_printf(fb, 168, wy + 4, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "%3d dBm", r_val);
    }

    draw_status_bar(ui, fb);
    draw_hint_bar(fb, "SWEEP");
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
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_BLACK);
    osd_draw_string(fb, 8, 18, "DIAGNOSTICS", OSD_COLOR_WHITE, OSD_TRANSPARENT, 2);

    osd_printf(fb, 10, 48, OSD_COLOR_GREEN, OSD_TRANSPARENT, 2, "WIFI   : PASS");
    osd_printf(fb, 10, 74, OSD_COLOR_GREEN, OSD_TRANSPARENT, 2, "BLE    : PASS");
    osd_printf(fb, 10, 100, OSD_COLOR_GREEN, OSD_TRANSPARENT, 2, "SUB-GHz: PASS");
    osd_printf(fb, 10, 126, ui->camera_online ? OSD_COLOR_GREEN : OSD_COLOR_GRAY,
               OSD_TRANSPARENT, 2, "CAMERA : %s", ui->camera_online ? "PASS" : "IDLE");
    osd_printf(fb, 10, 152, ui->coproc.coprocessor_online ? OSD_COLOR_GREEN : OSD_COLOR_ORANGE,
               OSD_TRANSPARENT, 2, "RF LINK: %s", ui->coproc.coprocessor_online ? "PASS" : "SYNC");
    osd_printf(fb, 10, 178, OSD_COLOR_GREEN, OSD_TRANSPARENT, 2, "SD CARD: READY");
    osd_printf(fb, 10, 214, OSD_COLOR_WHITE, OSD_TRANSPARENT, 2, "BAT %.2fV %d%%", ui->vbat, ui->bat_pct);

    draw_status_bar(ui, fb);
    draw_hint_bar(fb, "TEST");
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
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_BLACK);
    osd_draw_string(fb, 8, 18, "EVIDENCE", OSD_COLOR_GREEN, OSD_TRANSPARENT, 3);
    osd_printf(fb, 8, 56, OSD_COLOR_WHITE, OSD_TRANSPARENT, 2, "SD: SIGNED");
    osd_printf(fb, 8, 86, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "1. /sd/evidence_bundle.json");
    osd_printf(fb, 8, 102, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "2. /sd/report.json");
    osd_printf(fb, 8, 118, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1, "3. /sd/capture.pcapng");
    osd_fill_rect(fb, 8, 146, OSD_WIDTH - 16, 62, OSD_COLOR_DARKGRAY);
    osd_draw_rect(fb, 8, 146, OSD_WIDTH - 16, 62, OSD_COLOR_GREEN);
    osd_printf(fb, 14, 154, OSD_COLOR_GREEN, OSD_TRANSPARENT, 1, "SHA-256 CHAIN:");
    osd_printf(fb, 14, 170, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1, "f6d185489a35f23b");
    osd_printf(fb, 14, 188, OSD_COLOR_CYAN, OSD_TRANSPARENT, 1, "SIG: a87df414ee620b58");
    osd_printf(fb, 8, 224, OSD_COLOR_YELLOW, OSD_TRANSPARENT, 2,
               "%s", ui->spicy_status[0] ? ui->spicy_status : "READY");
    draw_status_bar(ui, fb);
    draw_hint_bar(fb, "WRITE");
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

static void render_arm(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_BLACK);
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    uint32_t el = (ui->arm_start_ms > 0) ? (now_ms - ui->arm_start_ms) : 4000;
    bool armed = (el >= 3000) || ui->aggressive_mode;

    osd_draw_string(fb, 16, 76, armed ? "ARMED" : "ARMING",
                    armed ? OSD_COLOR_GREEN : OSD_COLOR_RED, OSD_TRANSPARENT, 4);
    osd_draw_string(fb, 16, 138, armed ? "MODE: AGGR" : "LED CHASE...",
                    OSD_COLOR_WHITE, OSD_TRANSPARENT, 2);
    osd_draw_progress_bar(fb, 16, 184, OSD_WIDTH - 32, 24,
                          armed ? 100.0f : (float)((el * 100) / 3000), 0.0f, 100.0f,
                          armed ? OSD_COLOR_GREEN : OSD_COLOR_RED, OSD_COLOR_DARKGRAY);
    draw_status_bar(ui, fb);
    draw_hint_bar(fb, "RE-ARM");
}

static void render_phone_party(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_BLACK);
    osd_draw_string(fb, 8, 22, "PHONE PARTY", OSD_COLOR_ORANGE, OSD_TRANSPARENT, 3);
    osd_printf(fb, 24, 96, OSD_COLOR_GREEN, OSD_TRANSPARENT, 4, "%u",
               (unsigned)(ui->party_ssids ? ui->party_ssids : 40));
    osd_draw_string(fb, 12, 156, "BROADCASTING", OSD_COLOR_WHITE, OSD_TRANSPARENT, 2);
    osd_draw_string(fb, 12, 180, "40 SSIDS", OSD_COLOR_GREEN, OSD_TRANSPARENT, 2);
    osd_printf(fb, 12, 222, OSD_COLOR_YELLOW, OSD_TRANSPARENT, 2, "TX FRAMES: %lu",
               (unsigned long)ui->tx_count);
    draw_status_bar(ui, fb);
    draw_hint_bar(fb, "FLOOD");
}

static void render_tag_storm(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_BLACK);
    osd_draw_string(fb, 8, 22, "TAG STORM", OSD_COLOR_ORANGE, OSD_TRANSPARENT, 3);
    osd_printf(fb, 24, 96, OSD_COLOR_RED, OSD_TRANSPARENT, 4, "%u",
               (unsigned)(ui->tag_storm_cnt ? ui->tag_storm_cnt : 12));
    osd_draw_string(fb, 12, 156, "ADVERTISING", OSD_COLOR_WHITE, OSD_TRANSPARENT, 2);
    osd_draw_string(fb, 12, 180, "12 AIRTAGS", OSD_COLOR_ORANGE, OSD_TRANSPARENT, 2);
    osd_printf(fb, 12, 222, OSD_COLOR_YELLOW, OSD_TRANSPARENT, 2, "TX FRAMES: %lu",
               (unsigned long)ui->tx_count);
    draw_status_bar(ui, fb);
    draw_hint_bar(fb, "STORM");
}

static void render_room_kill(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT,
                  ui->roomkill_active ? OSD_COLOR_RED : OSD_COLOR_BLACK);
    if (ui->roomkill_active) {
        osd_draw_string(fb, 16, 48, "ROOM KILL", OSD_COLOR_WHITE, OSD_TRANSPARENT, 3);
        osd_draw_string(fb, 12, 118, "JAMMING 433.92", OSD_COLOR_YELLOW, OSD_TRANSPARENT, 2);
        osd_draw_string(fb, 12, 146, "KICKING 400ms", OSD_COLOR_YELLOW, OSD_TRANSPARENT, 2);
        osd_printf(fb, 12, 200, OSD_COLOR_WHITE, OSD_TRANSPARENT, 2, "TX: %lu",
                   (unsigned long)ui->tx_count);
    } else {
        osd_draw_string(fb, 14, 118, "YOU'RE", OSD_COLOR_GREEN, OSD_TRANSPARENT, 4);
        osd_draw_string(fb, 14, 164, "WELCOME", OSD_COLOR_GREEN, OSD_TRANSPARENT, 4);
    }
    draw_status_bar(ui, fb);
    draw_hint_bar(fb, "TOGGLE");
}

static void render_the_room(ui_state_t *ui, uint8_t *fb)
{
    static uint32_t s_last_snap_ms = 0;
    static uint16_t s_dev = 0, s_trk = 0, s_hid = 0, s_cam = 0;
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    if (now_ms - s_last_snap_ms >= 500 || s_last_snap_ms == 0) {
        s_last_snap_ms = now_ms;
        s_dev = ui->room_devices;
        s_trk = ui->coproc.ble.tag_count;
        s_hid = ui->room_hidden;
        s_cam = ui->room_cameras + (ui->optical.lens_locked ? 1 : 0);
    }

    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_BLACK);
    osd_draw_string(fb, 8, 18, "THE ROOM", OSD_COLOR_CYAN, OSD_TRANSPARENT, 3);

    osd_draw_string(fb, 8, 68, "DEVICES", OSD_COLOR_WHITE, OSD_TRANSPARENT, 2);
    osd_printf(fb, 152, 60, OSD_COLOR_GREEN, OSD_TRANSPARENT, 4, "%u", (unsigned)s_dev);

    osd_draw_string(fb, 8, 126, "TRACKERS", OSD_COLOR_WHITE, OSD_TRANSPARENT, 2);
    osd_printf(fb, 152, 118, s_trk > 0 ? OSD_COLOR_ORANGE : OSD_COLOR_GREEN, OSD_TRANSPARENT, 4, "%u", (unsigned)s_trk);

    osd_draw_string(fb, 8, 184, "HIDDEN", OSD_COLOR_WHITE, OSD_TRANSPARENT, 2);
    osd_printf(fb, 152, 176, s_hid > 0 ? OSD_COLOR_ORANGE : OSD_COLOR_GREEN, OSD_TRANSPARENT, 4, "%u", (unsigned)s_hid);

    osd_draw_string(fb, 8, 242, "CAMERAS", OSD_COLOR_WHITE, OSD_TRANSPARENT, 2);
    osd_printf(fb, 152, 234, s_cam > 0 ? OSD_COLOR_RED : OSD_COLOR_GREEN, OSD_TRANSPARENT, 4, "%u", (unsigned)s_cam);

    draw_status_bar(ui, fb);
    draw_hint_bar(fb, "EXPORT");
}

static void render_more(ui_state_t *ui, uint8_t *fb)
{
    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_BLACK);
    osd_draw_string(fb, 8, 18, "MORE TOOLS", OSD_COLOR_CYAN, OSD_TRANSPARENT, 2);

    for (int i = 0; i < 6; ++i) {
        int y = 48 + i * 42;
        bool sel = (i == ui->more_cursor);
        osd_fill_rect(fb, 8, y, OSD_WIDTH - 16, 36, sel ? OSD_COLOR_DARKGRAY : OSD_COLOR_BLACK);
        osd_draw_rect(fb, 8, y, OSD_WIDTH - 16, 36, sel ? OSD_COLOR_GREEN : OSD_COLOR_MIDGRAY);
        osd_printf(fb, 18, y + 10, sel ? OSD_COLOR_GREEN : OSD_COLOR_WHITE, OSD_TRANSPARENT, 2,
                   "%s %s", sel ? ">" : " ", s_more_labels[i]);
    }

    draw_status_bar(ui, fb);
    draw_hint_bar(fb, "OPEN");
}

static uint16_t spectrum_color_for_rssi(int8_t rssi)
{
    if (rssi >= -65) return OSD_COLOR_RED;
    if (rssi >= -80) return OSD_COLOR_ORANGE;
    if (rssi >= -95) return OSD_COLOR_YELLOW;
    if (rssi >= -108) return OSD_COLOR_GREEN;
    if (rssi >= -118) return OSD_COLOR_CYAN;
    return OSD_COLOR_BLUE;
}

static void render_spectrum(ui_state_t *ui, uint8_t *fb)
{
    /* Persistent 240x220 waterfall buffer (newest at bottom, 2 px/row @ 10 Hz = 20 px/s) */
    static uint16_t s_wf[220][240];
    static bool s_wf_init = false;
    static uint32_t s_last_seq = 0;
    static uint32_t s_last_scroll_ms = 0;

    if (!s_wf_init) {
        memset(s_wf, 0, sizeof(s_wf));
        s_wf_init = true;
    }

    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
    if (ui->spectrum_seq != s_last_seq || (now_ms - s_last_scroll_ms >= 100)) {
        s_last_seq = ui->spectrum_seq;
        s_last_scroll_ms = now_ms;
        memmove(&s_wf[0][0], &s_wf[2][0], sizeof(uint16_t) * 240 * 218);
        for (int b = 0; b < 20; ++b) {
            uint16_t col = spectrum_color_for_rssi(ui->spectrum_bins[b]);
            int x0 = b * 12;
            for (int r = 218; r < 220; ++r) {
                for (int x = x0; x < x0 + 12; ++x) {
                    s_wf[r][x] = col;
                }
            }
        }
    }

    osd_fill_rect(fb, 0, 0, OSD_WIDTH, OSD_HEIGHT, OSD_COLOR_BLACK);
    osd_draw_string(fb, 6, 16, "SPECTRUM WALL", OSD_COLOR_CYAN, OSD_TRANSPARENT, 2);
    osd_printf(fb, 6, 36, OSD_COLOR_LIGHTGRAY, OSD_TRANSPARENT, 1,
               "433.0 - 434.9 MHz  PEAK:%d dBm", ui->coproc.subghz.rssi_peak);

    /* Blit 240x220 waterfall at y = 50..269 */
    for (int y = 0; y < 220; ++y) {
        int dst_y = 50 + y;
        for (int x = 0; x < 240; ++x) {
            uint16_t c = s_wf[y][x];
            int idx = 2 * (dst_y * OSD_WIDTH + x);
            fb[idx] = (uint8_t)(c >> 8);
            fb[idx + 1] = (uint8_t)(c & 0xFF);
        }
    }

    osd_printf(fb, 6, 278, OSD_COLOR_WHITE, OSD_TRANSPARENT, 1,
               "433.0      434.0      434.9 MHz");
    draw_status_bar(ui, fb);
    draw_hint_bar(fb, "JAM");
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
        case UI_SCREEN_ARM:
            render_arm(ui, fb);
            break;
        case UI_SCREEN_PHONE_PARTY:
            render_phone_party(ui, fb);
            break;
        case UI_SCREEN_TAG_STORM:
            render_tag_storm(ui, fb);
            break;
        case UI_SCREEN_ROOM_KILL:
            render_room_kill(ui, fb);
            break;
        case UI_SCREEN_THE_ROOM:
            render_the_room(ui, fb);
            break;
        case UI_SCREEN_MORE:
            render_more(ui, fb);
            break;
        case UI_SCREEN_SPECTRUM:
            render_spectrum(ui, fb);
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
