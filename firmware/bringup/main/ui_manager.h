/* ui_manager.h — SpyScan Tactical UI State Machine & Screen Manager
 *
 * Coordinates 7 dedicated counter-surveillance screens, tactile button navigation
 * (UP / SELECT / BACK), optical frame overlays, and RF coprocessor telemetry.
 */

#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "osd_draw.h"
#include "spyscan_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UI_SCREEN_SPLASH = 0,       /* S0: Boot Splash / ARM */
    UI_SCREEN_MENU,             /* S1: 6-Tile Demo Launcher */
    UI_SCREEN_ARM,              /* Tile 0: ARM */
    UI_SCREEN_PHONE_PARTY,      /* Tile 1: PHONE PARTY */
    UI_SCREEN_TAG_STORM,        /* Tile 2: TAG STORM */
    UI_SCREEN_ROOM_KILL,        /* Tile 3: ROOM KILL */
    UI_SCREEN_THE_ROOM,         /* Tile 4: THE ROOM */
    UI_SCREEN_MORE,             /* MORE Drawer (LENS/SUB-GHz/SPECTRUM/X-RAY/HOLD-OFF/DIAG) */
    UI_SCREEN_SPECTRUM,         /* SPECTRUM WALL (SX1278 240x220 waterfall) */
    UI_SCREEN_AUTO_FINDER,      /* Unified All-In-One Camera Finder + Report */
    UI_SCREEN_OPTICAL,          /* LENS: Cat's Eye Retroreflection + Surge */
    UI_SCREEN_RANGE,            /* S3: Retro-Spot Optical Ranging */
    UI_SCREEN_IR_HUNTER,        /* S4: Passive NIR Night-Vision */
    UI_SCREEN_WIFI_RADAR,       /* S5: Wi-Fi Proximity Radar */
    UI_SCREEN_OFFENSIVE,        /* S6: Offensive (Deauth/Beacon/Evil/SAE) */
    UI_SCREEN_HARVEST,          /* S7: Harvest (PMKID/WPS/Probe) */
    UI_SCREEN_CAPTURE,          /* S8: Capture (pcapng/22000) */
    UI_SCREEN_FLASH_STIMULUS,   /* S9: Flash Provocation Challenge */
    UI_SCREEN_SUBGHZ,           /* S10: Sub-1 GHz RF Bug Hunter */
    UI_SCREEN_VITALS,           /* S11: CSI Vitals (BPM/SNR) */
    UI_SCREEN_HOSTILE_RF,       /* S12: Hostile RF Detector */
    UI_SCREEN_REPORT,           /* S13: Report & EXPORT Bundle */
    UI_SCREEN_BLE_SNIFFER,      /* BLE Covert Bug Hunter */
    UI_SCREEN_DIAGNOSTICS,      /* System Telemetry & Battery */
    UI_SCREEN_SPICY,            /* Phase 2: 17 Spicy Set Codenames */
    UI_SCREEN_COUNT
} ui_screen_t;

typedef enum {
    UI_BTN_NONE      = 0,
    UI_BTN_UP        = 1,
    UI_BTN_SEL       = 2,
    UI_BTN_BACK      = 4,
    UI_BTN_SEL_LONG  = 8,
} ui_button_event_t;

/* Optical Pipeline Telemetry */
typedef struct {
    int   aec;
    bool  diff_view;
    bool  use_off_axis;
    bool  lens_locked;
    int   target_x;
    int   target_y;
    int   peak_val;
    float snr;
    int   hot_px;
    float fps;
    float range_cm;
    float spot_fill;
} ui_optical_telemetry_t;

/* Boss Methods Inter-Board Telemetry */
typedef struct {
    float       optical_range_cm;
    float       spot_fill;
    uint32_t    spot_px;
    uint16_t    ftm_dist_cm;
    int8_t      ftm_rssi;
    char        cached_ssid[34];
    uint8_t     cached_bssid[6];
    uint8_t     cached_ch;
    uint16_t    vitals_bpm;
    int16_t     vitals_snr;
    char        ir_class[20];
    uint32_t    ir_freq;
    uint32_t    ir_duty;
    char        hostile_technique[32];
    uint32_t    hostile_score;
    bool        hostile_flagged;
} ui_boss_telemetry_t;

/* Global UI Master State */
typedef struct {
    ui_screen_t screen;
    int         menu_cursor;
    
    /* Hardware Telemetry */
    float       vbat;
    int         bat_pct;
    bool        camera_online;
    bool        subghz_online;
    bool        ble_online;
    bool        ir_hw_triggered;
    uint32_t    ir_hw_trigger_time;

    /* Panic stop & 14px auto-dismiss banner (2 s) */
    uint32_t    last_back_ms;
    bool        panic_stop_pending;
    bool        s6_alt_mode;
    bool        s10_alt_mode;
    char        banner_text[48];
    uint16_t    banner_color;
    uint32_t    banner_until_ms;
    
    /* Subsystems */
    ui_optical_telemetry_t      optical;
    spyscan_coprocessor_state_t coproc;
    ui_boss_telemetry_t         boss;

    /* Phase 2: Spicy Set state */
    int         spicy_cursor;
    int         spicy_exec_idx;
    bool        aggressive_mode;
    bool        roomkill_active;
    bool        led_text_active;
    bool        disco_active;
    uint32_t    hide_seek_start_ms;
    uint8_t     hide_seek_found;
    uint32_t    hold_line_start_ms;
    float       live_surge;
    float       live_p;
    int         xray_dev;
    uint8_t     xray_ch[14];
    char        spicy_status[36];

    /* Demo UI v2: Launcher, THE ROOM, SPECTRUM WALL */
    int         more_cursor;
    uint32_t    arm_start_ms;
    uint16_t    party_ssids;
    uint16_t    tag_storm_cnt;
    uint16_t    room_devices;
    uint16_t    room_hidden;
    uint16_t    room_cameras;
    int8_t      spectrum_bins[20];
    uint32_t    spectrum_seq;

    /* Phase 1 TX instrumentation */
    uint32_t    tx_count;
    uint32_t    tx_err_count;
    uint32_t    tx_led_until_ms;
} ui_state_t;

/* Public API */
void ui_manager_init(ui_state_t *ui);
void ui_manager_handle_button(ui_state_t *ui, int btn_mask);
void ui_manager_render(ui_state_t *ui, uint8_t *fb);
void ui_manager_feed_record(ui_state_t *ui, const char *line);
void ui_hostile_flag(const char *technique);
void ui_set_hostile_score(uint32_t score);
bool ui_get_hostile_status(char *out_technique, uint32_t *out_score);
void ui_show_banner(ui_state_t *ui, const char *text, uint16_t color);
bool ui_screen_module_ok(const ui_state_t *ui, ui_screen_t screen);

#ifdef __cplusplus
}
#endif

