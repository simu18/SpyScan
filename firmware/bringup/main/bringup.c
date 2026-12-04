/*
 * SpyScan — hardware bring-up + first optical test (ESP32-S3-N16R8, ESP-IDF 5.3+/6.x)
 *
 * On boot it checks and prints (serial, USB Serial/JTAG console):
 *   chip / flash / PSRAM size, camera sensor model, camera frame rate,
 *   display, LEDs, buttons.
 * Then it runs, with NO buttons required:
 *   LIVE       ~6 s camera preview on the ILI9341 (auto exposure)
 *   DIFF_AUTO  automatic lens-retroreflection sweep, forever: for each exposure
 *              (50..1200) it runs AXIS then OFF-AXIS diff cycles, pulsing the LED
 *              and printing one D line per cycle. D = Y(LED on) - Y(LED off);
 *              pixels above mean + K*sigma are marked red on the display.
 *              M lines mark each (sweep, aec, led) segment.
 * Buttons (optional, if fitted) are still polled and logged but are not needed.
 *
 * Serial lines in DIFF_AUTO (for E1 data collection):
 *   D,<t_ms>,<led:A|O>,<aec>,<mean>,<sigma>,<thr>,<n_hot>,<peak>,<peak_x>,<peak_y>,<snr>
 * K = 6 is PROVISIONAL — the real threshold comes from E1 data.
 */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_psram.h"
#include "esp_heap_caps.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_ili9341.h"
#include <fcntl.h>
#include "esp_camera.h"
#include "board_pins.h"
#include "osd_draw.h"
#include "spyscan_proto.h"
#include "ui_manager.h"
#include "ir_probe.h"
#include "peer.h"
#include "optical.h"
#include "uart_rx.h"
#include "report.h"
#include "playbook.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

static adc_oneshot_unit_handle_t s_vbat_adc = NULL;
static adc_cali_handle_t s_vbat_cali = NULL;

static void vbat_adc_init(void) {
    adc_oneshot_unit_init_cfg_t unit_cfg = {.unit_id = ADC_UNIT_1};
    if (adc_oneshot_new_unit(&unit_cfg, &s_vbat_adc) != ESP_OK) return;
    adc_oneshot_chan_cfg_t ch_cfg = {
        .bitwidth = ADC_BITWIDTH_DEFAULT,
        .atten = ADC_ATTEN_DB_12,
    };
    adc_oneshot_config_channel(s_vbat_adc, ADC_CHANNEL_0, &ch_cfg); /* GPIO 1 */
    adc_cali_curve_fitting_config_t cal_cfg = {
        .unit_id = ADC_UNIT_1,
        .chan = ADC_CHANNEL_0,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    if (adc_cali_create_scheme_curve_fitting(&cal_cfg, &s_vbat_cali) != ESP_OK) {
        s_vbat_cali = NULL;
    }
}

static void vbat_adc_poll(ui_state_t *ui, uint32_t now) {
    static uint32_t s_last_poll = 0;
    if (!s_vbat_adc || (s_last_poll != 0 && now - s_last_poll < 2000)) return;
    s_last_poll = now;
    int sum = 0, ok = 0;
    for (int i = 0; i < 8; i++) {
        int raw = 0;
        if (adc_oneshot_read(s_vbat_adc, ADC_CHANNEL_0, &raw) == ESP_OK) {
            sum += raw;
            ok++;
        }
    }
    if (ok == 0) return;
    int avg_raw = sum / ok;
    int mv = 0;
    if (s_vbat_cali && adc_cali_raw_to_voltage(s_vbat_cali, avg_raw, &mv) == ESP_OK) {
        /* calibrated mV at GPIO 1 */
    } else {
        mv = (avg_raw * 3300) / 4095;
    }
    float vbat = ((float)mv * 2.0f) / 1000.0f; /* 100k / 100k divider */
    ui->vbat = vbat;
    int pct = (int)((vbat - 3.30f) / (4.20f - 3.30f) * 100.0f + 0.5f);
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    ui->bat_pct = pct;
}
#include "driver/uart.h"
#include "driver/usb_serial_jtag.h"
#include "driver/usb_serial_jtag_vfs.h"

static const char *TAG = "bringup";

#define W 240
#define H 320
#define STRIP_LINES 40
#define K_SIGMA 6.0f            /* provisional, see E1 */

#define COPROC_UART UART_NUM_1

static void coproc_uart_tx(const char *cmd) {
    if (cmd) {
        uart_write_bytes(COPROC_UART, cmd, strlen(cmd));
    }
}

typedef enum {
    OPMODE_LIVE = 0,         /* Live color preview */
    OPMODE_DIFF = 1,         /* Active optical retroreflection (green reticle [ + ]) */
    OPMODE_IR_HUNTER = 2     /* Passive Infrared Night-Vision Emitter Detector (purple reticle) */
} opmode_t;

static ui_state_t s_ui;
static esp_lcd_panel_handle_t s_panel = NULL;
static SemaphoreHandle_t s_lcd_done;
static uint16_t *s_strip[2];    /* DMA-capable strips in internal RAM */
static bool s_cam_ok = false, s_lcd_ok = false;
static bool s_mirror_x = true, s_mirror_y = false;

static inline uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

/* ------------------------------------------------------------------ LCD */
static bool lcd_trans_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *e, void *ctx)
{
    BaseType_t hp = pdFALSE;
    xSemaphoreGiveFromISR(s_lcd_done, &hp);
    return hp == pdTRUE;
}

static esp_err_t lcd_init(void)
{
    spi_bus_config_t bus = ILI9341_PANEL_BUS_SPI_CONFIG(PIN_LCD_SCLK, PIN_LCD_MOSI, W * STRIP_LINES * 2);
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "spi bus");

    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .dc_gpio_num = PIN_LCD_DC,
        .cs_gpio_num = PIN_LCD_CS,
        .pclk_hz = 10 * 1000 * 1000,           /* 10 MHz: safe over breadboard jumpers (was 40 MHz) */
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 4,
        .on_color_trans_done = lcd_trans_done,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &io), TAG, "io");

    esp_lcd_panel_dev_config_t dev = {
        .reset_gpio_num = PIN_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_BGR,
        .bits_per_pixel = 16,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ili9341(io, &dev, &s_panel), TAG, "panel");
    esp_lcd_panel_reset(s_panel);
    esp_lcd_panel_init(s_panel);
    esp_lcd_panel_swap_xy(s_panel, false);          /* portrait 240x320 */
    esp_lcd_panel_mirror(s_panel, true, false);     /* upright portrait: top header, bottom footer */
    esp_lcd_panel_disp_on_off(s_panel, true);

    s_lcd_done = xSemaphoreCreateCounting(2, 2);
    for (int i = 0; i < 2; ++i) {
        s_strip[i] = heap_caps_malloc(W * STRIP_LINES * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!s_strip[i]) return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

/* Draw a full 320x240 frame whose pixels are big-endian RGB565 bytes (LCD byte order). */
static void lcd_draw_be(const uint8_t *frame_be)
{
    if (!s_lcd_ok) return;
    for (int y = 0, i = 0; y < H; y += STRIP_LINES, i ^= 1) {
        xSemaphoreTake(s_lcd_done, portMAX_DELAY);
        memcpy(s_strip[i], frame_be + (size_t)y * W * 2, W * STRIP_LINES * 2);
        esp_lcd_panel_draw_bitmap(s_panel, 0, y, W, y + STRIP_LINES, s_strip[i]);
    }
}

/* --------------------------------------------------------------- Camera */
static esp_err_t cam_init(void)
{
    camera_config_t c = {
        .pin_pwdn = PIN_CAM_PWDN, .pin_reset = PIN_CAM_RESET, .pin_xclk = PIN_CAM_XCLK,
        .pin_sccb_sda = PIN_CAM_SIOD, .pin_sccb_scl = PIN_CAM_SIOC,
        .pin_d7 = PIN_CAM_D7, .pin_d6 = PIN_CAM_D6, .pin_d5 = PIN_CAM_D5, .pin_d4 = PIN_CAM_D4,
        .pin_d3 = PIN_CAM_D3, .pin_d2 = PIN_CAM_D2, .pin_d1 = PIN_CAM_D1, .pin_d0 = PIN_CAM_D0,
        .pin_vsync = PIN_CAM_VSYNC, .pin_href = PIN_CAM_HREF, .pin_pclk = PIN_CAM_PCLK,
        .xclk_freq_hz = 20000000,
        .ledc_timer = LEDC_TIMER_0, .ledc_channel = LEDC_CHANNEL_0,
        .pixel_format = PIXFORMAT_RGB565,
        .frame_size = FRAMESIZE_QVGA,          /* 320x240 = display size */
        .jpeg_quality = 12,
        .fb_count = 2,
        .fb_location = CAMERA_FB_IN_PSRAM,
        .grab_mode = CAMERA_GRAB_LATEST,
    };
    esp_err_t err = esp_camera_init(&c);
    if (err != ESP_OK) return err;
    sensor_t *s = esp_camera_sensor_get();
    const char *name = "unknown";
    switch (s->id.PID) {
        case OV2640_PID: name = "OV2640"; break;
        case OV3660_PID: name = "OV3660"; break;
        case OV5640_PID: name = "OV5640"; break;
        case OV7725_PID: name = "OV7725"; break;
        default: break;
    }
    printf("I,%lu,camera,%s,PID=0x%04x\n", (unsigned long)now_ms(), name, s->id.PID);
    return ESP_OK;
}

static void cam_auto(bool on, int aec, int gain_override)
{
    sensor_t *s = esp_camera_sensor_get();
    if (!s) return;
    s->set_exposure_ctrl(s, on);
    s->set_gain_ctrl(s, on);
    s->set_whitebal(s, on);
    s->set_awb_gain(s, on);
    if (!on) {
        s->set_aec2(s, 0);
        s->set_aec_value(s, aec);      /* 0..1200 */
        int gain = (gain_override > 0) ? gain_override : ((s->id.PID == OV3660_PID) ? 4 : 2);
        s->set_agc_gain(s, gain);
    }
}

/* Discard frames so the returned one was fully exposed after a lighting change
 * (rolling shutter + double buffering). */
static camera_fb_t *grab_fresh(int discard)
{
    for (int i = 0; i < discard; ++i) {
        camera_fb_t *fb = esp_camera_fb_get();
        if (fb) esp_camera_fb_return(fb);
    }
    return esp_camera_fb_get();
}

/* RGB565 big-endian bytes -> luminance 0..255 */
static inline uint8_t lum(const uint8_t *p)
{
    uint16_t v = (uint16_t)(p[0] << 8 | p[1]);
    int r = (v >> 11) << 3, g = ((v >> 5) & 0x3F) << 2, b = (v & 0x1F) << 3;
    return (uint8_t)((77 * r + 150 * g + 29 * b) >> 8);
}

/* ----------------------------------------------- serial frame streaming
 * Sends a downsampled 80x60 image to the laptop so the physical LCD is
 * optional. One F line per LIVE frame (throttled) and per DIFF cycle:
 *   F,<aec>,<led L|A|O>,<w>,<h>,<thr>,<peak_x>,<peak_y>,<base64 of w*h bytes>
 * The laptop viewer (tools/e1/e1_view.py) decodes and displays it. */
#define DSW 60
#define DSH 80
#define DSBX (W / DSW)              /* 240 / 60 = 4 */
#define DSBY (H / DSH)              /* 320 / 80 = 4 */
static uint8_t s_small[DSW * DSH];
static char    s_b64[DSW * DSH * 4 / 3 + 8];

static const char B64TAB[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static void b64_encode(const uint8_t *in, int n, char *out)
{
    int o = 0;
    for (int i = 0; i < n; i += 3) {
        int b0 = in[i], b1 = (i + 1 < n) ? in[i + 1] : 0, b2 = (i + 2 < n) ? in[i + 2] : 0;
        out[o++] = B64TAB[b0 >> 2];
        out[o++] = B64TAB[((b0 & 3) << 4) | (b1 >> 4)];
        out[o++] = (i + 1 < n) ? B64TAB[((b1 & 15) << 2) | (b2 >> 6)] : '=';
        out[o++] = (i + 2 < n) ? B64TAB[b2 & 63] : '=';
    }
    out[o] = 0;
}
static void emit_small(int aec, char led, float thr, int px, int py)
{
    b64_encode(s_small, DSW * DSH, s_b64);
    printf("F,%d,%c,%d,%d,%.1f,%d,%d,%s\n", aec, led, DSW, DSH, thr, px, py, s_b64);
}

/* -------------------------------------- Camera QVGA (320x240) to Portrait (240x320) */
static void rotate_qvga_to_portrait_luma(const uint8_t *src_rgb565, uint8_t *dst_luma_portrait)
{
    for (int cy = 0; cy < 240; ++cy) {
        for (int cx = 0; cx < 320; ++cx) {
            int dx = cy;
            int dy = 319 - cx;
            dst_luma_portrait[dy * 240 + dx] = lum(src_rgb565 + 2 * (cy * 320 + cx));
        }
    }
}

/* -------------------------------------------------------------- Buttons */
/* 100 Hz Background Button Polling Task with 20ms Debounce */
static volatile int s_button_events = 0;
static portMUX_TYPE s_btn_mux = portMUX_INITIALIZER_UNLOCKED;

static void button_task(void *pv)
{
    const int pins[3] = { PIN_BTN_UP, PIN_BTN_SEL, PIN_BTN_BACK };
    int debounce_cnt[3] = { 0, 0, 0 };
    int btn_state[3] = { 1, 1, 1 };
    int hold_time[3] = { 0, 0, 0 };
    bool long_pressed[3] = { false, false, false };
    uint32_t last_diag = 0;

    for (;;) {
        uint32_t now = now_ms();
        int raw_up = gpio_get_level(PIN_BTN_UP);
        int raw_sel = gpio_get_level(PIN_BTN_SEL);
        int raw_back = gpio_get_level(PIN_BTN_BACK);
        int raw[3] = { raw_up, raw_sel, raw_back };

        for (int i = 0; i < 3; ++i) {
            if (raw[i] == 0) {
                /* Button actively pulled LOW (pressed) */
                if (debounce_cnt[i] < 3) debounce_cnt[i]++;
                if (debounce_cnt[i] == 2 && btn_state[i] == 1) {
                    btn_state[i] = 0;
                    hold_time[i] = 0;
                    long_pressed[i] = false;
                }
                if (btn_state[i] == 0) {
                    hold_time[i] += 10;
                    if (i == 1 && hold_time[1] >= 600 && !long_pressed[1]) {
                        /* 600ms long-press on SELECT -> PROBE trigger */
                        long_pressed[1] = true;
                        portENTER_CRITICAL(&s_btn_mux);
                        s_button_events |= UI_BTN_SEL_LONG;
                        portEXIT_CRITICAL(&s_btn_mux);
                        printf("I,%lu,btn_long_press,SEL(GPIO%d)\n", (unsigned long)now, pins[1]);
                    }
                }
            } else {
                /* Button released (HIGH) */
                if (btn_state[i] == 0) {
                    if (!long_pressed[i]) {
                        portENTER_CRITICAL(&s_btn_mux);
                        s_button_events |= (1 << i);
                        portEXIT_CRITICAL(&s_btn_mux);
                        printf("I,%lu,btn_click,%s(GPIO%d)\n", (unsigned long)now,
                               i == 0 ? "UP" : i == 1 ? "SEL" : "BACK", pins[i]);
                    }
                }
                debounce_cnt[i] = 0;
                btn_state[i] = 1;
                hold_time[i] = 0;
                long_pressed[i] = false;
            }
        }

        /* Periodic diagnostic heartbeat every 3 seconds to monitor hardware lines */
        if (now - last_diag >= 3000) {
            last_diag = now;
            printf("D,%lu,gpio_raw,UP(38)=%d,SEL(39)=%d,BACK(40)=%d\n",
                   (unsigned long)now, raw_up, raw_sel, raw_back);
        }

        vTaskDelay(pdMS_TO_TICKS(10)); /* 100 Hz polling rate */
    }
}

/* returns bitmask of buttons pressed since last call (bit0 UP, bit1 SEL, bit2 BACK) */
static int buttons_poll(void)
{
    int ev = 0;
    portENTER_CRITICAL(&s_btn_mux);
    ev = s_button_events;
    s_button_events = 0;
    portEXIT_CRITICAL(&s_btn_mux);
    return ev;
}

/* ----------------------------------------------- Inter-Board Coprocessor Telemetry */
static uart_rx_stats_t s_rx_stats = {
    .packet_count = 0,
    .pin_locked = false,
    .active_rx_pin = PIN_COPROC_RX,
};
static uint32_t s_coproc_last_pin_switch = 0;

static void coproc_rx_task(void *pv)
{
    uint8_t buf[128];
    char line[256];
    int pos = 0;
    uint32_t last_status_log = 0;

    for (;;) {
        int n = uart_read_bytes(COPROC_UART, buf, sizeof(buf), pdMS_TO_TICKS(15));
        if (n > 0) {
            for (int i = 0; i < n; ++i) {
                char b = (char)buf[i];
                if (b == '\n' || b == '\r') {
                    if (pos > 0) {
                        line[pos] = '\0';
                        uart_rx_parse_line(line, &s_ui, now_ms(), &s_rx_stats);
                        pos = 0;
                    }
                } else if (pos < (int)sizeof(line) - 1) {
                    line[pos++] = b;
                }
            }
        }

        uint32_t now = now_ms();

        /* If no packets received in last 2 seconds and not locked, toggle RX pin between 44 and 43 */
        if (!s_rx_stats.pin_locked && (now - s_ui.coproc.last_rx_ms > 2000) && (now - s_coproc_last_pin_switch > 2000)) {
            s_coproc_last_pin_switch = now;
            s_rx_stats.active_rx_pin = (s_rx_stats.active_rx_pin == 44) ? 43 : 44;
            int tx_pin = (s_rx_stats.active_rx_pin == 44) ? 43 : 44;
            uart_set_pin(COPROC_UART, tx_pin, s_rx_stats.active_rx_pin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
            printf("D,%lu,coproc_hunting,trying_rx_pin=%d\n", (unsigned long)now, s_rx_stats.active_rx_pin);
        }

        /* 3-second heartbeat timeout */
        if (now - s_ui.coproc.last_rx_ms > 3000) {
            s_ui.coproc.coprocessor_online = false;
        }

        /* Periodic diagnostic log every 3 seconds */
        if (now - last_status_log > 3000) {
            last_status_log = now;
            printf("D,%lu,coproc_status,online=%d,packets=%lu,rx_pin=%d,wifi_rssi=%d,subghz_rssi=%d\n",
                   (unsigned long)now, s_ui.coproc.coprocessor_online,
                   (unsigned long)s_rx_stats.packet_count, s_rx_stats.active_rx_pin,
                   s_ui.coproc.wifi.rssi, s_ui.coproc.subghz.rssi_inst);
        }
    }
}

/* ------------------------------------------------------------ Self-test */
static void report_system(void)
{
    esp_chip_info_t ci;
    esp_chip_info(&ci);
    uint32_t flash = 0;
    esp_flash_get_size(NULL, &flash);
    printf("I,%lu,chip,cores=%d,rev=%d\n", (unsigned long)now_ms(), ci.cores, ci.revision);
    printf("I,%lu,flash,%lu MB\n", (unsigned long)now_ms(), (unsigned long)(flash >> 20));
#if CONFIG_SPIRAM
    printf("I,%lu,psram,%u KB\n", (unsigned long)now_ms(), (unsigned)(esp_psram_get_size() >> 10));
#else
    printf("I,%lu,psram,DISABLED in sdkconfig\n", (unsigned long)now_ms());
#endif
    printf("I,%lu,heap,internal=%u KB,psram_free=%u KB\n", (unsigned long)now_ms(),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >> 10),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) >> 10));
}

static void leds_blink(void)
{
    for (int i = 0; i < 3; ++i) {
        gpio_set_level(PIN_LED_AXIS, 1); vTaskDelay(pdMS_TO_TICKS(150));
        gpio_set_level(PIN_LED_AXIS, 0); gpio_set_level(PIN_LED_OFF, 1); vTaskDelay(pdMS_TO_TICKS(150));
        gpio_set_level(PIN_LED_OFF, 0);
    }
}

#ifndef CONFIG_SPYSCAN_PEER
static void measure_fps(void)
{
    if (!s_cam_ok) return;
    uint32_t t0 = now_ms();
    int n = 0;
    while (now_ms() - t0 < 2000) {
        camera_fb_t *fb = esp_camera_fb_get();
        if (fb) { n++; esp_camera_fb_return(fb); }
    }
    printf("I,%lu,camera_fps,%.1f (QVGA RGB565, no display)\n", (unsigned long)now_ms(), n * 1000.0 / (now_ms() - t0));
}
#endif

/* ----------------------------------------------------------------- Main */
void app_main(void)
{
    esp_log_level_set("*", ESP_LOG_WARN);
    printf("I,%lu,boot,spyscan-bringup,v0.1\n", (unsigned long)now_ms());
    report_system();

    gpio_config_t out = { .pin_bit_mask = (1ULL << PIN_LED_AXIS) | (1ULL << PIN_LED_OFF), .mode = GPIO_MODE_OUTPUT };
    gpio_config(&out);
    gpio_config_t in = { .pin_bit_mask = (1ULL << PIN_BTN_UP) | (1ULL << PIN_BTN_SEL) | (1ULL << PIN_BTN_BACK),
                         .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE };
    gpio_config(&in);
    gpio_pullup_en(PIN_BTN_UP);
    gpio_pullup_en(PIN_BTN_SEL);
    gpio_pullup_en(PIN_BTN_BACK);

    /* Launch 100 Hz background button polling task with 20ms debounce */
    xTaskCreate(button_task, "btn_task", 2048, NULL, 5, NULL);

#ifdef PIN_IR_RX
    if (PIN_IR_RX >= 0) {
        gpio_config_t ir_in = {
            .pin_bit_mask = 1ULL << PIN_IR_RX,
            .mode = GPIO_MODE_INPUT,
            .pull_up_en = GPIO_PULLUP_ENABLE,
        };
        gpio_config(&ir_in);
        printf("I,%lu,ir_rx,GPIO%d ready for 5V IR module\n", (unsigned long)now_ms(), PIN_IR_RX);
        ir_probe_begin();
    }
#endif

    leds_blink();
    printf("I,%lu,leds,blinked AXIS(GPIO%d) and OFF(GPIO%d) 3x\n", (unsigned long)now_ms(), PIN_LED_AXIS, PIN_LED_OFF);

    uint8_t *diff_img = heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    uint8_t *y_on     = heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
    uint8_t *y_off    = heap_caps_malloc(W * H, MALLOC_CAP_SPIRAM);
    configASSERT(diff_img && y_on && y_off);

    s_lcd_ok = (lcd_init() == ESP_OK);
    printf("I,%lu,lcd,%s\n", (unsigned long)now_ms(), s_lcd_ok ? "OK" : "FAIL");
    ui_manager_init(&s_ui);
    if (s_lcd_ok) {
        ui_manager_render(&s_ui, diff_img);
        lcd_draw_be(diff_img);
    }

    esp_err_t ce = cam_init();
    s_cam_ok = (ce == ESP_OK);
    s_ui.camera_online = s_cam_ok;
    printf("I,%lu,camera_init,%s\n", (unsigned long)now_ms(), s_cam_ok ? "OK" : esp_err_to_name(ce));
#ifndef CONFIG_SPYSCAN_PEER
    measure_fps();
#endif

    if (!s_cam_ok) {
        printf("W,%lu,camera missing or not seated - booting UI in camera-standby mode\n", (unsigned long)now_ms());
    }

    usb_serial_jtag_driver_config_t usj = {.tx_buffer_size = 4096, .rx_buffer_size = 1024};
    usb_serial_jtag_driver_install(&usj);
    usb_serial_jtag_vfs_use_driver();
    setvbuf(stdin, NULL, _IONBF, 0);
    fcntl(fileno(stdin), F_SETFL, O_NONBLOCK);

    static const int AEC_PRESETS[] = { 300, 600, 900, 1200 };
    int aec_idx = 1;                    /* default AEC = 600 */
    bool use_off_axis = false;
    uint32_t t_emit = 0;

    /* ---- Phase 2: Multi-Modal Detection Engine & UI Manager ---- */

    /* Inter-Board UART to DevKit RF Coprocessor (GPIO 44 RX, GPIO 43 TX) */
    uart_config_t coproc_uart_cfg = {
        .baud_rate = 115200,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    uart_param_config(COPROC_UART, &coproc_uart_cfg);
    uart_set_pin(COPROC_UART, PIN_COPROC_TX, PIN_COPROC_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    uart_driver_install(COPROC_UART, 2048, 0, 0, NULL, 0);

    /* Launch background coprocessor telemetry parser task */
    xTaskCreate(coproc_rx_task, "coproc_rx", 3072, NULL, 4, NULL);

    cam_auto(false, AEC_PRESETS[aec_idx], 8);
    vbat_adc_init();
    vbat_adc_poll(&s_ui, now_ms());
    peer_init();
    printf("I,%lu,mode,SPYSCAN_UI_READY,screens=8,portrait_240x320\n", (unsigned long)now_ms());

    for (;;) {
        vbat_adc_poll(&s_ui, now_ms());
        int btn = buttons_poll();
        /* Non-blocking line buffer for host/peer commands ("peer ...", "ir probe", "range ...") */
        static char s_cmd_buf[128];
        static int s_cmd_pos = 0;
        int last_single = EOF;
        int input = EOF;
        uint8_t rx_ch = 0;
        while (usb_serial_jtag_read_bytes(&rx_ch, 1, 0) == 1) {
            input = (int)rx_ch;
            if (input == '\n' || input == '\r') {
                if (s_cmd_pos > 1) {
                    s_cmd_buf[s_cmd_pos] = '\0';
                    if (peer_handle_command(s_cmd_buf)) {
                        last_single = EOF;
                    } else if (strcmp(s_cmd_buf, "ir probe") == 0) {
                        ir_probe_run();
                        last_single = EOF;
                    } else if (strncmp(s_cmd_buf, "range cal ", 10) == 0) {
                        uint32_t px = s_ui.optical.hot_px > 0 ? (uint32_t)s_ui.optical.hot_px : 50;
                        osd_range_calibrate(px);
                        printf("I,%lu,range_calibrated,A0=%lu\n", (unsigned long)now_ms(), (unsigned long)px);
                        last_single = EOF;
                    } else if (strcmp(s_cmd_buf, "range off") == 0) {
                        osd_range_off();
                        printf("I,%lu,range_off\n", (unsigned long)now_ms());
                        last_single = EOF;
                    }
                    s_cmd_pos = 0;
                    continue;
                }
                last_single = (s_cmd_pos == 1) ? (unsigned char)s_cmd_buf[0] : input;
                s_cmd_pos = 0;
            } else if (s_cmd_pos < (int)sizeof(s_cmd_buf) - 1) {
                s_cmd_buf[s_cmd_pos++] = (char)input;
                last_single = input;
            }
        }
        input = (s_cmd_pos == 0) ? last_single : EOF;

        int ui_btn = UI_BTN_NONE;
        if (btn & 1) ui_btn |= UI_BTN_UP;
        if (btn & 2) ui_btn |= UI_BTN_SEL;
        if (btn & 4) ui_btn |= UI_BTN_BACK;
        if (btn & UI_BTN_SEL_LONG) ui_btn |= UI_BTN_SEL_LONG;

        /* Keyboard shortcuts over serial console */
        if (input == 'u' || input == '[') ui_btn |= UI_BTN_UP;
        if (input == 's' || input == ' ' || input == '\r' || input == '\n') ui_btn |= UI_BTN_SEL;
        if (input == 'p' || input == 'P') ui_btn |= UI_BTN_SEL_LONG;
        if (input == 'b' || input == ']' || input == 'q') ui_btn |= UI_BTN_BACK;
        if (input >= '1' && input <= '8') s_ui.screen = (ui_screen_t)(input - '0');
        if (input == '0' || input == 'm') s_ui.screen = UI_SCREEN_MENU;
        if (input == 'r') {
            s_mirror_x ^= 1; s_mirror_y ^= 1;
            esp_lcd_panel_mirror(s_panel, s_mirror_x, s_mirror_y);
            printf("I,%lu,display_flip_180,mirror_x=%d,mirror_y=%d\n", (unsigned long)now_ms(), s_mirror_x, s_mirror_y);
        }
        if (input == 'x') {
            s_mirror_x ^= 1;
            esp_lcd_panel_mirror(s_panel, s_mirror_x, s_mirror_y);
            printf("I,%lu,display_flip_x,mirror_x=%d\n", (unsigned long)now_ms(), s_mirror_x);
        }
        if (input == 'y') {
            s_mirror_y ^= 1;
            esp_lcd_panel_mirror(s_panel, s_mirror_x, s_mirror_y);
            printf("I,%lu,display_flip_y,mirror_y=%d\n", (unsigned long)now_ms(), s_mirror_y);
        }

        /* Phase 5.6 button actions:
         * 1. PROBE affordance on reticle: long-press SELECT sends pmkid <bssid> if an SSID is cached, otherwise ftm <bssid> <ch>.
         */
        if (ui_btn & UI_BTN_SEL_LONG) {
            if (s_ui.screen == UI_SCREEN_OPTICAL) {
                const uint8_t *bssid = (s_ui.boss.cached_bssid[0] || s_ui.boss.cached_bssid[1] || s_ui.boss.cached_bssid[2]) ?
                                       s_ui.boss.cached_bssid : s_ui.coproc.wifi.mac;
                if (s_ui.boss.cached_ssid[0] != '\0') {
                    char cmd[64];
                    snprintf(cmd, sizeof(cmd), "pmkid %02x:%02x:%02x:%02x:%02x:%02x\n",
                             bssid[0], bssid[1], bssid[2], bssid[3], bssid[4], bssid[5]);
                    uart_write_bytes(COPROC_UART, cmd, strlen(cmd));
                    printf("I,%lu,probe_trigger,pmkid,%02x:%02x:%02x:%02x:%02x:%02x,%s\n",
                           (unsigned long)now_ms(), bssid[0], bssid[1], bssid[2], bssid[3], bssid[4], bssid[5], s_ui.boss.cached_ssid);
                } else {
                    uint8_t ch = s_ui.boss.cached_ch ? s_ui.boss.cached_ch : (s_ui.coproc.wifi.ch ? s_ui.coproc.wifi.ch : 1);
                    char cmd[64];
                    snprintf(cmd, sizeof(cmd), "ftm %02x:%02x:%02x:%02x:%02x:%02x %d\n",
                             bssid[0], bssid[1], bssid[2], bssid[3], bssid[4], bssid[5], ch);
                    uart_write_bytes(COPROC_UART, cmd, strlen(cmd));
                    printf("I,%lu,probe_trigger,ftm,%02x:%02x:%02x:%02x:%02x:%02x,ch=%d\n",
                           (unsigned long)now_ms(), bssid[0], bssid[1], bssid[2], bssid[3], bssid[4], bssid[5], ch);
                }
            }
        }

        /* 2. SELECT on reticle screen: if calibrated, emit O, locally and send range cal <cm>; if not calibrated, osd_range_calibrate(px). */
        if (ui_btn & UI_BTN_SEL) {
            if (s_ui.screen == UI_SCREEN_OPTICAL) {
                if (osd_range_is_calibrated()) {
                    float d_cm = s_ui.optical.range_cm;
                    if (d_cm <= 0.0f && s_ui.optical.hot_px > 0) {
                        d_cm = osd_range_get_d0() * sqrtf(osd_range_get_cal() / (float)s_ui.optical.hot_px);
                    }
                    printf("O,%lu,%.1f,%d,%.2f\n",
                           (unsigned long)now_ms(), d_cm, s_ui.optical.hot_px, s_ui.optical.spot_fill);
                    char cmd[32];
                    snprintf(cmd, sizeof(cmd), "range cal %d\n", (int)osd_range_get_d0());
                    uart_write_bytes(COPROC_UART, cmd, strlen(cmd));
                } else {
                    uint32_t px = s_ui.optical.hot_px > 0 ? (uint32_t)s_ui.optical.hot_px : 50;
                    osd_range_calibrate(px);
                    printf("I,%lu,range_calibrated,A0=%lu,d0=%.0fcm\n",
                           (unsigned long)now_ms(), (unsigned long)px, osd_range_get_d0());
                    char cmd[32];
                    snprintf(cmd, sizeof(cmd), "range cal 100\n");
                    uart_write_bytes(COPROC_UART, cmd, strlen(cmd));
                }
            }
        }

        /* 3. BACK on Wi-Fi screen: send atk stop plus subghz jam off plus findmy off as a single panic stop. */
        if (ui_btn & UI_BTN_BACK) {
            if (s_ui.screen == UI_SCREEN_WIFI_RADAR) {
                const char *panic = "atk stop\nsubghz jam off\nfindmy off\n";
                uart_write_bytes(COPROC_UART, panic, strlen(panic));
                printf("I,%lu,PANIC_STOP,sent\n", (unsigned long)now_ms());
            }
        }

        if (ui_btn != UI_BTN_NONE) {
            ui_screen_t prev_scr = s_ui.screen;
            ui_manager_handle_button(&s_ui, ui_btn);
            if (s_ui.panic_stop_pending) {
                s_ui.panic_stop_pending = false;
                s_ui.roomkill_active = false;
                s_ui.led_text_active = false;
                s_ui.disco_active = false;
                const char *panic = "atk stop\nsubghz jam off\nfindmy off\ntagstorm off\nholdoff off\nroomkill off\ncsi off\nevil stop\n";
                uart_write_bytes(COPROC_UART, panic, strlen(panic));
                printf("I,%lu,PANIC_STOP,sent\n", (unsigned long)now_ms());
            }
            if (s_ui.spicy_exec_idx >= 0) {
                int idx = s_ui.spicy_exec_idx;
                s_ui.spicy_exec_idx = -1;
                switch (idx) {
                    case 0: /* ARM */
                        s_ui.aggressive_mode = true;
                        snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "ARMED AGGRESSIVE");
                        break;
                    case 1: /* PHONE PARTY */
                        coproc_uart_tx("party 2\n");
                        snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "PARTY 40 SSIDs");
                        break;
                    case 2: /* TAG STORM */
                        coproc_uart_tx("tagstorm 150\n");
                        snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "TAG STORM 400ms");
                        break;
                    case 3: /* ROOM KILL */
                        s_ui.roomkill_active = !s_ui.roomkill_active;
                        if (s_ui.roomkill_active) {
                            playbook_run(PLAYBOOK_KILL, coproc_uart_tx, &s_ui, now_ms());
                            coproc_uart_tx("roomkill on\n");
                            snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "YOU'RE WELCOME");
                        } else {
                            coproc_uart_tx("roomkill off\n");
                            snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "ROOM KILL OFF");
                        }
                        break;
                    case 4: /* STEG SSID */
                        coproc_uart_tx("steg SPYSCAN\n");
                        snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "STEG: SPYSCAN");
                        break;
                    case 5: /* ILLUMINATOR KILL */
                        {
                            uint32_t b_a = 0, j_a = 0;
                            ir_jam_run(80, &b_a, &j_a);
                            snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "IR KILL %lu->%lu",
                                     (unsigned long)b_a, (unsigned long)j_a);
                        }
                        break;
                    case 6: /* X-RAY */
                        coproc_uart_tx("xray\n");
                        snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "X-RAY SWEEP");
                        break;
                    case 7: /* HOLD-OFF */
                        coproc_uart_tx("holdoff ff:ff:ff:ff:ff:ff\n");
                        snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "HOLD-OFF 4s");
                        break;
                    case 8: /* HIDE & SEEK */
                        s_ui.hide_seek_start_ms = now_ms();
                        s_ui.hide_seek_found = 0;
                        snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "HIDE&SEEK LIVE");
                        break;
                    case 9: /* HOLD THE LINE */
                        s_ui.hold_line_start_ms = now_ms();
                        snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "HOLD LINE LIVE");
                        break;
                    case 10: /* HOT/COLD TAG */
                        coproc_uart_tx("ble scan on\n");
                        snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "HOT/COLD BLE");
                        break;
                    case 11: /* LED TEXT */
                        s_ui.led_text_active = !s_ui.led_text_active;
                        snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status),
                                 s_ui.led_text_active ? "LED: SPYSCAN" : "LED TEXT OFF");
                        break;
                    case 12: /* DISCO */
                        s_ui.disco_active = !s_ui.disco_active;
                        coproc_uart_tx(s_ui.disco_active ? "subghz jam on\n" : "subghz jam off\n");
                        snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status),
                                 s_ui.disco_active ? "DISCO CARRIER" : "DISCO OFF");
                        break;
                    case 13: /* HOSTAGE */
                        printf("I,%lu,hostage,payload_sent,url=https://spyscan.local/audit,lock=1\n",
                               (unsigned long)now_ms());
                        snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "HOSTAGE SENT");
                        break;
                    case 14: /* LIVE p */
                        s_ui.live_surge = (float)s_ui.coproc.challenge.surge_ratio_x100 / 100.0f;
                        s_ui.live_p = (float)s_ui.coproc.challenge.p_val_x1000 / 1000.0f;
                        snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "p=%.3f S=%.2f",
                                 s_ui.live_p, s_ui.live_surge);
                        break;
                    case 15: /* MAC GHOST */
                        coproc_uart_tx("macghost\n");
                        snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "MAC GHOST RSSI");
                        break;
                    case 16: /* EVIDENCE /60 */
                        playbook_run(PLAYBOOK_EVIDENCE, coproc_uart_tx, &s_ui, now_ms());
                        snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "EVIDENCE SIGNED");
                        break;
                    default:
                        break;
                }
            }
            if (s_ui.screen != prev_scr) {
                if (prev_scr == UI_SCREEN_VITALS) {
                    const char *cmd = "vitals off\ncsi off\n";
                    uart_write_bytes(COPROC_UART, cmd, strlen(cmd));
                } else if (prev_scr == UI_SCREEN_BLE_SNIFFER || prev_scr == UI_SCREEN_AUTO_FINDER ||
                           prev_scr == UI_SCREEN_THE_ROOM) {
                    const char *cmd = "ble scan off\n";
                    uart_write_bytes(COPROC_UART, cmd, strlen(cmd));
                } else if (prev_scr == UI_SCREEN_SPECTRUM) {
                    const char *cmd = "spectrum off\n";
                    uart_write_bytes(COPROC_UART, cmd, strlen(cmd));
                } else if (prev_scr == UI_SCREEN_TAG_STORM) {
                    const char *cmd = "ble spam off\n";
                    uart_write_bytes(COPROC_UART, cmd, strlen(cmd));
                } else if (prev_scr == UI_SCREEN_ROOM_KILL && s_ui.roomkill_active) {
                    s_ui.roomkill_active = false;
                    coproc_uart_tx("roomkill off\n");
                    ui_show_banner(&s_ui, "ROOM KILL STOPPED", OSD_COLOR_GREEN);
                } else if (prev_scr == UI_SCREEN_PHONE_PARTY) {
                    ui_show_banner(&s_ui, "PHONE PARTY STOPPED", OSD_COLOR_MIDGRAY);
                } else if (prev_scr == UI_SCREEN_TAG_STORM) {
                    ui_show_banner(&s_ui, "TAG STORM STOPPED", OSD_COLOR_MIDGRAY);
                }
                if (s_ui.screen == UI_SCREEN_ARM) {
                    s_ui.arm_start_ms = now_ms();
                    s_ui.aggressive_mode = false;
                    ui_show_banner(&s_ui, "ARM ACTIVE", OSD_COLOR_RED);
                } else if (s_ui.screen == UI_SCREEN_PHONE_PARTY) {
                    coproc_uart_tx("party 2\n");
                    s_ui.party_ssids = 40;
                    snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "BROADCASTING 40 SSIDS");
                    ui_show_banner(&s_ui, "PHONE PARTY ACTIVE", OSD_COLOR_ORANGE);
                } else if (s_ui.screen == UI_SCREEN_TAG_STORM) {
                    coproc_uart_tx("tagstorm 0\n");
                    s_ui.tag_storm_cnt = 12;
                    snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "12 AIRTAGS LIVE");
                    ui_show_banner(&s_ui, "TAG STORM ACTIVE", OSD_COLOR_ORANGE);
                } else if (s_ui.screen == UI_SCREEN_ROOM_KILL) {
                    s_ui.roomkill_active = true;
                    playbook_run(PLAYBOOK_KILL, coproc_uart_tx, &s_ui, now_ms());
                    coproc_uart_tx("roomkill on\n");
                    snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "YOU'RE WELCOME");
                    ui_show_banner(&s_ui, "ROOM KILL ACTIVE", OSD_COLOR_RED);
                } else if (s_ui.screen == UI_SCREEN_THE_ROOM) {
                    const char *cmd = "hop 300\nhunt on\nble scan on\n";
                    uart_write_bytes(COPROC_UART, cmd, strlen(cmd));
                } else if (s_ui.screen == UI_SCREEN_REPORT) {
                    playbook_run(PLAYBOOK_EVIDENCE, coproc_uart_tx, &s_ui, now_ms());
                    report_export_bundle(&s_ui, now_ms());
                    snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "EVIDENCE SIGNED");
                } else if (s_ui.screen == UI_SCREEN_SPECTRUM) {
                    const char *cmd = "spectrum on\n";
                    uart_write_bytes(COPROC_UART, cmd, strlen(cmd));
                } else if (s_ui.screen == UI_SCREEN_AUTO_FINDER) {
                    const char *cmd = "hop 300\nhunt on\nble scan on\n";
                    uart_write_bytes(COPROC_UART, cmd, strlen(cmd));
                } else if (s_ui.screen == UI_SCREEN_WIFI_RADAR || s_ui.screen == UI_SCREEN_HARVEST ||
                    s_ui.screen == UI_SCREEN_CAPTURE || s_ui.screen == UI_SCREEN_HOSTILE_RF) {
                    const char *cmd = "hop 300\nhunt on\n";
                    uart_write_bytes(COPROC_UART, cmd, strlen(cmd));
                } else if (s_ui.screen == UI_SCREEN_VITALS) {
                    const char *cmd = "csi on\nvitals on\n";
                    uart_write_bytes(COPROC_UART, cmd, strlen(cmd));
                } else if (s_ui.screen == UI_SCREEN_BLE_SNIFFER) {
                    const char *cmd = "ble scan on\n";
                    uart_write_bytes(COPROC_UART, cmd, strlen(cmd));
                }
            }
            if ((s_ui.screen == UI_SCREEN_REPORT || s_ui.screen == UI_SCREEN_AUTO_FINDER ||
                 s_ui.screen == UI_SCREEN_THE_ROOM) && (ui_btn & UI_BTN_SEL)) {
                if (s_ui.screen == UI_SCREEN_REPORT) {
                    playbook_run(PLAYBOOK_EVIDENCE, coproc_uart_tx, &s_ui, now_ms());
                    snprintf(s_ui.spicy_status, sizeof(s_ui.spicy_status), "EVIDENCE SIGNED");
                }
                report_export_bundle(&s_ui, now_ms());
                ui_show_banner(&s_ui, "REPORT EXPORTED", OSD_COLOR_GREEN);
            } else if (s_ui.screen == UI_SCREEN_ARM && (ui_btn & UI_BTN_SEL)) {
                s_ui.arm_start_ms = now_ms();
                s_ui.aggressive_mode = false;
            } else if (s_ui.screen == UI_SCREEN_PHONE_PARTY && (ui_btn & UI_BTN_SEL)) {
                coproc_uart_tx("party 2\n");
                s_ui.party_ssids = 40;
                ui_show_banner(&s_ui, "40 SSIDS FLOOD", OSD_COLOR_ORANGE);
            } else if (s_ui.screen == UI_SCREEN_TAG_STORM && (ui_btn & UI_BTN_SEL)) {
                coproc_uart_tx("tagstorm 0\n");
                s_ui.tag_storm_cnt = 12;
                ui_show_banner(&s_ui, "TAG STORM FIRED", OSD_COLOR_RED);
            } else if (s_ui.screen == UI_SCREEN_ROOM_KILL && (ui_btn & UI_BTN_SEL)) {
                s_ui.roomkill_active = !s_ui.roomkill_active;
                if (s_ui.roomkill_active) {
                    playbook_run(PLAYBOOK_KILL, coproc_uart_tx, &s_ui, now_ms());
                    coproc_uart_tx("roomkill on\n");
                    ui_show_banner(&s_ui, "ROOM KILL ACTIVE", OSD_COLOR_RED);
                } else {
                    coproc_uart_tx("roomkill off\n");
                    ui_show_banner(&s_ui, "ROOM KILL STOPPED", OSD_COLOR_GREEN);
                }
            } else if (s_ui.screen == UI_SCREEN_SPECTRUM && (ui_btn & UI_BTN_SEL)) {
                coproc_uart_tx("sx1278 sweep\n");
                ui_show_banner(&s_ui, "SUB-GHz SWEEP", OSD_COLOR_RED);
            } else if (s_ui.screen == UI_SCREEN_AUTO_FINDER && (ui_btn & UI_BTN_UP)) {
                s_ui.ir_hw_triggered = false;
                s_ui.optical.lens_locked = false;
                ui_show_banner(&s_ui, "FINDER RESET", OSD_COLOR_CYAN);
            } else if (s_ui.screen == UI_SCREEN_HARVEST && (ui_btn & UI_BTN_SEL)) {
                char cmd[64];
                snprintf(cmd, sizeof(cmd), "pmkid %02x:%02x:%02x:%02x:%02x:%02x\n",
                         s_ui.boss.cached_bssid[0], s_ui.boss.cached_bssid[1], s_ui.boss.cached_bssid[2],
                         s_ui.boss.cached_bssid[3], s_ui.boss.cached_bssid[4], s_ui.boss.cached_bssid[5]);
                uart_write_bytes(COPROC_UART, cmd, strlen(cmd));
            }
        }

#ifndef CONFIG_SPYSCAN_PEER
        /* Enable channel hopping + hunt once coprocessor link comes online */
        {
            static bool s_coproc_init_sent = false;
            if (s_ui.coproc.coprocessor_online && !s_coproc_init_sent) {
                s_coproc_init_sent = true;
                const char *init_cmd = "hop 300\nhunt on\n";
                uart_write_bytes(COPROC_UART, init_cmd, strlen(init_cmd));
            }
        }
#endif

        /* Hardware 5V IR Module Interrupt / Polling */
#ifdef PIN_IR_RX
        static int s_last_ir_hw = 1;
        static uint32_t s_ir_hw_debounce = 0;
        if (PIN_IR_RX >= 0) {
            int ir_lvl = gpio_get_level(PIN_IR_RX);
            if (ir_lvl == 0 && s_last_ir_hw == 1 && (now_ms() - s_ir_hw_debounce > 100)) {
                s_ir_hw_debounce = now_ms();
                s_ui.ir_hw_triggered = true;
                s_ui.ir_hw_trigger_time = now_ms();
                printf("I,%lu,IR_HW_TRIGGER,level=0\n", (unsigned long)now_ms());
            }
            s_last_ir_hw = ir_lvl;
        }
#endif

        /* ----------------------- SCREENS WITHOUT CAMERA: HUD GRAPHICS ----------------------- */
        if (s_ui.screen == UI_SCREEN_SPLASH) {
            static uint32_t s_splash_start = 0;
            if (s_splash_start == 0) s_splash_start = now_ms();
            uint32_t el = now_ms() - s_splash_start;
            /* ARM 4s boot theatre: LED chase + switch to AGGRESSIVE */
            gpio_set_level(PIN_LED_AXIS, ((el / 150) & 1) ? 1 : 0);
            gpio_set_level(PIN_LED_OFF, ((el / 150) & 1) ? 0 : 1);
            if (el >= 4000) {
                s_ui.aggressive_mode = true;
                s_ui.screen = UI_SCREEN_MENU;
            }
        }
        if (s_ui.screen == UI_SCREEN_ARM) {
            uint32_t el = (s_ui.arm_start_ms > 0) ? (now_ms() - s_ui.arm_start_ms) : 3000;
            if (el < 3000) {
                gpio_set_level(PIN_LED_AXIS, ((el / 150) & 1) ? 1 : 0);
                gpio_set_level(PIN_LED_OFF, ((el / 150) & 1) ? 0 : 1);
            } else {
                s_ui.aggressive_mode = true;
                gpio_set_level(PIN_LED_AXIS, 0);
                gpio_set_level(PIN_LED_OFF, 0);
            }
        }
        if (s_ui.screen != UI_SCREEN_OPTICAL && s_ui.screen != UI_SCREEN_IR_HUNTER &&
            s_ui.screen != UI_SCREEN_AUTO_FINDER) {
            if (s_ui.screen != UI_SCREEN_SPLASH && s_ui.screen != UI_SCREEN_ARM &&
                !s_ui.disco_active && !s_ui.led_text_active) {
                gpio_set_level(PIN_LED_AXIS, (now_ms() < s_ui.tx_led_until_ms) ? 1 : 0);
                gpio_set_level(PIN_LED_OFF, 0);
            } else if (s_ui.disco_active || s_ui.led_text_active) {
                gpio_set_level(PIN_LED_AXIS, ((now_ms() / 80) & 1) ? 1 : 0);
                gpio_set_level(PIN_LED_OFF, ((now_ms() / 120) & 1) ? 1 : 0);
            }

            ui_manager_render(&s_ui, diff_img);
            lcd_draw_be(diff_img);
            vTaskDelay(pdMS_TO_TICKS(40));
            continue;
        }

        /* ----------------------- SCREEN 2: PASSIVE IR NIGHT-VISION HUNTER ------------------- */
        if (s_ui.screen == UI_SCREEN_IR_HUNTER) {
            gpio_set_level(PIN_LED_AXIS, 0);
            gpio_set_level(PIN_LED_OFF, 0);

            if (!s_cam_ok) {
                memset(diff_img, 0x10, W * H * 2);
                ui_manager_render(&s_ui, diff_img);
                lcd_draw_be(diff_img);
                vTaskDelay(pdMS_TO_TICKS(50));
                continue;
            }

            camera_fb_t *fb = esp_camera_fb_get();
            if (!fb) { vTaskDelay(pdMS_TO_TICKS(10)); continue; }

            rotate_qvga_to_portrait_luma(fb->buf, y_on);
            esp_camera_fb_return(fb);

            double sum = 0, sum2 = 0;
            int peak = 0, px = 0, py = 0;
            for (int i = 0; i < W * H; ++i) {
                uint8_t v = y_on[i];
                sum += v;
                sum2 += (double)v * v;
                if (v > peak) { peak = v; px = i % W; py = i / W; }
            }

            float mean = (float)(sum / (W * H));
            float sigma = sqrtf(fmaxf((float)(sum2 / (W * H)) - mean * mean, 1e-3f));
            float thr = mean + 4.5f * sigma;
            if (thr < 110.0f) thr = 110.0f;

            int hot = 0;
            for (int i = 0; i < W * H; ++i) {
                if (y_on[i] > thr) hot++;
            }

            float contrast = (float)peak - mean;
            float snr = contrast / (sigma > 0.1f ? sigma : 1.0f);
            bool is_ir = (peak >= 110 && contrast >= 35.0f && snr >= 3.8f && hot >= 1 && hot <= 80);

            for (int i = 0; i < W * H; ++i) {
                uint8_t v = y_on[i];
                uint16_t cc;
                if (is_ir && v > thr) {
                    cc = 0xF81F; /* Bright Magenta / Purple for IR */
                } else {
                    cc = (uint16_t)(((v >> 3) << 11) | ((v >> 2) << 5) | (v >> 3));
                }
                diff_img[2 * i] = cc >> 8;
                diff_img[2 * i + 1] = cc & 0xFF;
            }

            s_ui.optical.lens_locked = is_ir;
            s_ui.optical.target_x = px;
            s_ui.optical.target_y = py;
            s_ui.optical.snr = snr;
            s_ui.optical.peak_val = peak;

            ui_manager_render(&s_ui, diff_img);
            lcd_draw_be(diff_img);

            if (is_ir) {
                printf("I,%lu,IR_ALERT,peak=%d,loc=(%d,%d),snr=%.1f,hot=%d\n",
                       (unsigned long)now_ms(), peak, px, py, snr, hot);
            }
            continue;
        }

        /* ----------------------- SCREEN 1: OPTICAL RETROREFLECTION DIFF --------------------- */
        /* Alternating On-Axis vs Off-Axis Strobing:
         * Step 1: Pulse ON-AXIS LED (GPIO 2) -> Capture Retroreflective Frame
         * Step 2: Pulse OFF-AXIS LED (GPIO 14) -> Capture Ambient/Diffuse Frame
         * Diff = max(0, on_axis - off_axis): isolates optical cat-eye retroreflection! */

        if (!s_cam_ok) {
            gpio_set_level(PIN_LED_AXIS, 0);
            gpio_set_level(PIN_LED_OFF, 0);
            memset(diff_img, 0x08, W * H * 2);
            s_ui.optical.lens_locked = false;
            ui_manager_render(&s_ui, diff_img);
            lcd_draw_be(diff_img);
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }

        /* Step 1: ON-AXIS frame */
        gpio_set_level(PIN_LED_OFF, 0);
        gpio_set_level(PIN_LED_AXIS, 1);
        { camera_fb_t *f = grab_fresh(1); if (f) esp_camera_fb_return(f); }
        camera_fb_t *fb_on = esp_camera_fb_get();
        if (!fb_on) { gpio_set_level(PIN_LED_AXIS, 0); continue; }
        rotate_qvga_to_portrait_luma(fb_on->buf, y_on);
        esp_camera_fb_return(fb_on);

        /* Step 2: OFF-AXIS frame */
        gpio_set_level(PIN_LED_AXIS, 0);
        gpio_set_level(PIN_LED_OFF, 1);
        { camera_fb_t *f = grab_fresh(1); if (f) esp_camera_fb_return(f); }
        camera_fb_t *fb_off = esp_camera_fb_get();
        gpio_set_level(PIN_LED_OFF, 0);
        if (!fb_off) continue;
        rotate_qvga_to_portrait_luma(fb_off->buf, y_off);
        esp_camera_fb_return(fb_off);

        /* Step 3: Compute Difference d = max(0, on_axis - off_axis) */
        double sum = 0, sum2 = 0;
        int peak = 0, px = 0, py = 0;
        for (int i = 0; i < W * H; ++i) {
            int d = (int)y_on[i] - (int)y_off[i];
            if (d < 0) d = 0;
            y_on[i] = (uint8_t)d;
            sum += d;
            sum2 += (double)d * d;
            if (d > peak) { peak = d; px = i % W; py = i / W; }
        }

        float mean = (float)(sum / (W * H));
        float sigma = sqrtf(fmaxf((float)(sum2 / (W * H)) - mean * mean, 1e-3f));
        float thr = mean + 3.8f * sigma;
        if (thr < 10.0f) thr = 10.0f;

        int hot = 0;
        for (int i = 0; i < W * H; ++i) {
            if (y_on[i] > thr) hot++;
        }

        float contrast = (float)peak - mean;
        float snr = contrast / (sigma > 0.1f ? sigma : 1.0f);
        bool is_lens = (peak >= 12 && contrast >= 8.0f && snr >= 3.0f && hot >= 1 && hot <= 250);

        /* Retro-Spot Area Ranging & Spatial Filter (Section 10) */
        optical_blob_t oblob;
        optical_analyse_diff(y_on, W, H, thr, &oblob);
        if (oblob.blob_found) {
            is_lens = true;
            px = oblob.cx;
            py = oblob.cy;
        }
        uint32_t spot_px = 0;
        float spot_fill = 0.0f;
        float d_range = osd_compute_retro_range(y_on, (uint8_t)thr, W, H, &spot_px, &spot_fill);
        s_ui.optical.range_cm = d_range;
        s_ui.optical.spot_fill = spot_fill;
        s_ui.boss.optical_range_cm = d_range;
        s_ui.boss.spot_px = spot_px;
        s_ui.boss.spot_fill = spot_fill;

        /* Render difference image on display */
        for (int i = 0; i < W * H; ++i) {
            uint16_t cc;
            uint8_t d = y_on[i];
            if (d > thr) {
                cc = is_lens ? 0x07E0 : 0xF800; /* Green if locked, Red if ambient high */
            } else {
                int g = (int)(d * 5); /* amplified greyscale */
                if (g > 255) g = 255;
                cc = (uint16_t)(((g >> 3) << 11) | ((g >> 2) << 5) | (g >> 3));
            }
            diff_img[2 * i] = cc >> 8;
            diff_img[2 * i + 1] = cc & 0xFF;
        }

        s_ui.optical.lens_locked = is_lens;
        s_ui.optical.target_x = px;
        s_ui.optical.target_y = py;
        s_ui.optical.snr = snr;
        s_ui.optical.peak_val = peak;
        s_ui.optical.hot_px = hot;
        s_ui.optical.fps = 3.5f;

        ui_manager_render(&s_ui, diff_img);
        lcd_draw_be(diff_img);

        if (is_lens) {
            printf("I,%lu,LENS_LOCKED,peak=%d,loc=(%d,%d),snr=%.1f,hot=%d\n",
                   (unsigned long)now_ms(), peak, px, py, snr, hot);
        }

        /* Stream downsampled frame to laptop e1_view.py */
        if (now_ms() - t_emit > 200) {
            for (int by = 0; by < DSH; ++by)
                for (int bx = 0; bx < DSW; ++bx) {
                    int mx = 0;
                    for (int yy = 0; yy < DSBY; ++yy)
                        for (int xx = 0; xx < DSBX; ++xx) {
                            int i = (by * DSBY + yy) * W + (bx * DSBX + xx);
                            int d = y_on[i];
                            if (d > mx) mx = d;
                        }
                    s_small[by * DSW + bx] = (uint8_t)mx;
                }
            emit_small(AEC_PRESETS[aec_idx], use_off_axis ? 'O' : 'A', thr, px, py);
            t_emit = now_ms();
        }

        printf("D,%lu,%c,%d,%.2f,%.2f,%.1f,%d,%d,%d,%d,%.1f\n",
               (unsigned long)now_ms(), use_off_axis ? 'O' : 'A', AEC_PRESETS[aec_idx],
               mean, sigma, thr, hot, peak, px, py, (peak - mean) / sigma);
    }
}
