/*
 * ir_probe.c — SpyScan Tactical IR Illuminator / Beacon Classifier via RMT.
 *
 * Captures IR demodulation pulse edge intervals over a 200 ms sampling window
 * on PIN_IR_RX (GPIO 3) and classifies the IR signature:
 *  - dc_array: Continuous DC night-vision emitter array
 *  - modulated_38k: 38 kHz modulated IR remote / modulated illuminator
 *  - pwm: Dimmed PWM emitter array with frequency and duty cycle fingerprint
 *  - idle: No IR carrier / emitter activity
 */

#include "ir_probe.h"
#include "board_pins.h"
#include "driver/rmt_rx.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <stdio.h>
#include <string.h>

#ifndef PIN_IR_RX
#define PIN_IR_RX 3
#endif

#define RMT_RES_HZ 1000000 /* 1 MHz -> 1 us tick resolution */
#define MAX_SYM 512

static const char *TAG = "ir_probe";

static rmt_channel_handle_t s_rx_chan = NULL;
static SemaphoreHandle_t s_rx_sem = NULL;
static rmt_symbol_word_t s_symbols[MAX_SYM];
static volatile size_t s_nsym = 0;

/* Edge-interval histogram, 200 ms window */
static uint32_t s_edges[1024];
static volatile size_t s_nedges = 0;

static bool IRAM_ATTR on_rx_done(rmt_channel_handle_t ch,
                                 const rmt_rx_done_event_data_t *ed,
                                 void *ctx) {
    BaseType_t high_task_wakeup = pdFALSE;
    s_nsym = ed->num_symbols;
    if (s_rx_sem) {
        xSemaphoreGiveFromISR(s_rx_sem, &high_task_wakeup);
    }
    return high_task_wakeup == pdTRUE;
}

esp_err_t ir_probe_begin(void) {
    if (s_rx_chan) return ESP_OK;

    if (!s_rx_sem) {
        s_rx_sem = xSemaphoreCreateBinary();
    }

    rmt_rx_channel_config_t rc = {
        .gpio_num = PIN_IR_RX,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = RMT_RES_HZ,
        .mem_block_symbols = 256,
        .flags.with_dma = false,
    };

    esp_err_t err = rmt_new_rx_channel(&rc, &s_rx_chan);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create RMT RX channel on GPIO %d: %s", PIN_IR_RX, esp_err_to_name(err));
        return err;
    }

    rmt_rx_event_callbacks_t cbs = {
        .on_recv_done = on_rx_done,
    };
    rmt_rx_register_event_callbacks(s_rx_chan, &cbs, NULL);
    rmt_enable(s_rx_chan);

    ESP_LOGI(TAG, "IR Probe initialized on GPIO %d (RMT 1 MHz)", PIN_IR_RX);
    return ESP_OK;
}

/* After capture: classify */
void ir_classify(void) {
    if (s_nedges < 8) {
        printf("D,0,idle,0\n");
        return;
    }

    uint32_t lo = 0xFFFFFFFF, hi = 0, sum = 0;
    for (size_t i = 1; i < s_nedges; i++) {
        uint32_t d = s_edges[i] - s_edges[i - 1];
        if (d < 50) continue; /* glitch */
        if (d < lo) lo = d;
        if (d > hi) hi = d;
        sum += d;
    }

    if (s_nedges <= 1) {
        printf("D,0,idle,0\n");
        return;
    }
    uint32_t mean = sum / (s_nedges - 1);

    if (hi > 100000) {
        printf("D,%lu,dc_array,0\n", (unsigned long)mean);
    } else if (mean < 60) {
        printf("D,%lu,modulated_38k,%lu\n", (unsigned long)mean, (unsigned long)hi);
    } else {
        uint32_t freq = (mean * 2 > 0) ? (1000000 / (mean * 2)) : 0;
        uint32_t duty = (lo + hi > 0) ? (lo * 100 / (lo + hi)) : 0;
        printf("D,%lu,pwm,%lu,%lu\n", (unsigned long)mean,
               (unsigned long)freq,
               (unsigned long)duty);
    }
}

esp_err_t ir_probe_run(void) {
    if (!s_rx_chan) {
        esp_err_t err = ir_probe_begin();
        if (err != ESP_OK) return err;
    }

    s_nsym = 0;
    s_nedges = 0;

    rmt_receive_config_t rc = {
        .signal_range_min_ns = 1000,         /* 1 us */
        .signal_range_max_ns = 200000000,    /* 200 ms timeout window */
    };

    /* Start RMT RX */
    rmt_receive(s_rx_chan, s_symbols, sizeof(s_symbols), &rc);

    /* Wait for 200 ms window */
    if (s_rx_sem) {
        xSemaphoreTake(s_rx_sem, pdMS_TO_TICKS(220));
    }

    /* Stop/re-arm channel */
    rmt_disable(s_rx_chan);
    rmt_enable(s_rx_chan);

    /* Unpack symbols to edge timestamp array */
    uint32_t t = 0;
    for (size_t i = 0; i < s_nsym && s_nedges < 1024; i++) {
        if (s_symbols[i].duration0 > 0) {
            t += s_symbols[i].duration0;
            s_edges[s_nedges++] = t;
        }
        if (s_nedges >= 1024) break;
        if (s_symbols[i].duration1 > 0) {
            t += s_symbols[i].duration1;
            s_edges[s_nedges++] = t;
        }
    }

    ir_classify();
    return ESP_OK;
}
