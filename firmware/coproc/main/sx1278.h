#pragma once

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SX1278_EXPECTED_VERSION 0x12

/** Initialize SX1278 over shared SPI2 (NSS=42, RESET=41, DIO0=40). */
bool sx1278_init(void);

/** True if SX1278 silicon version 0x12 was detected on SPI. */
bool sx1278_present(void);

/** Last read REG_VERSION (0x42). */
uint8_t sx1278_version(void);

/** Set RF carrier frequency in Hz (e.g. 433920000, 868000000, 915000000). */
esp_err_t sx1278_set_freq(uint32_t freq_hz);

/** Configure LoRa modem (sf=6..12, bw_reg=0..9, cr=1..4). */
esp_err_t sx1278_set_mode_lora(uint8_t sf, uint8_t bw_reg, uint8_t cr);

/** Configure FSK/OOK modem with target bitrate in bps. */
esp_err_t sx1278_set_mode_fsk(uint32_t bitrate_bps);

/** Enable +20 dBm PA_BOOST output (RegPaConfig + RegPaDac=0x87). */
esp_err_t sx1278_set_tx_power_20dbm(bool enable);

/** Read instantaneous RSSI in dBm. */
int sx1278_read_rssi(void);

/** Weak-signal frequency sweep; returns number of steps sampled. */
int sx1278_sweep(uint32_t start_hz, uint32_t step_hz, int steps,
                 int *peak_rssi_out, uint32_t *peak_freq_out);

/** Frequency sweep filling per-bin RSSI array (up to max_bins). */
int sx1278_sweep_bins(uint32_t start_hz, uint32_t step_hz, int steps,
                      int8_t *bins_out, int *peak_rssi_out,
                      uint32_t *peak_freq_out);

/** Dual-band relay check between CC1101 (433 MHz) and SX1278 (868/915 MHz). */
esp_err_t sx1278_relay_cc1101(uint32_t rx_freq_hz, uint32_t tx_freq_hz);

/** Continuous +20 dBm FSK/CW carrier jam on 433.92 MHz (true=ON, false=RX). */
esp_err_t sx1278_jam(bool on);

#ifdef __cplusplus
}
#endif
