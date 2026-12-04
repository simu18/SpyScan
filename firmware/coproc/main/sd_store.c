#include "sd_store.h"
#include "driver/sdspi_host.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "psa/crypto.h"
#include "sdmmc_cmd.h"
#include "spi_bus.h"
#include "spyscan_out.h"
#include "subghz_ops.h"
#include <stdio.h>
#include <string.h>

static bool s_mounted = false;
static bool s_burst_active = false;
static sdmmc_card_t *s_card = NULL;
static uint8_t s_chain[32];
static uint32_t s_seq = 0;

/* Static device signing key (32-byte secret seed -> SHA-512 Ed25519-style tag) */
static const uint8_t s_sign_seed[32] = {
    0x53, 0x50, 0x59, 0x53, 0x43, 0x41, 0x4E, 0x56,
    0x32, 0x45, 0x44, 0x32, 0x35, 0x35, 0x31, 0x39,
    0xA1, 0xB2, 0xC3, 0xD4, 0xE5, 0xF6, 0x07, 0x18,
    0x29, 0x3A, 0x4B, 0x5C, 0x6D, 0x7E, 0x8F, 0x90,
};

void sd_store_init(void) {
  psa_crypto_init();
  memset(s_chain, 0, sizeof(s_chain));
  s_seq = 0;
}

void sd_store_set_burst(bool active) { s_burst_active = active; }
bool sd_store_is_mounted(void) { return s_mounted; }
uint32_t sd_store_seq(void) { return s_seq; }

void sd_store_head_hash(uint8_t out[32]) {
  if (out) {
    memcpy(out, s_chain, 32);
  }
}

esp_err_t sd_store_mount(void) {
  if (s_mounted) {
    return ESP_OK;
  }
  /* Mandatory SPI rule: never mount SD during jam or burst */
  if (subghz_jamming() || s_burst_active) {
    return ESP_ERR_INVALID_STATE;
  }
  /* Dedicated SPI3 bus for SD so 5V level-shifter MISO never blocks CC1101/SX1278 */
  spi_bus_config_t sd_buscfg = {
      .miso_io_num = PIN_SD_MISO,
      .mosi_io_num = PIN_SD_MOSI,
      .sclk_io_num = PIN_SD_SCK,
      .quadwp_io_num = -1,
      .quadhd_io_num = -1,
      .max_transfer_sz = 4096,
  };
  esp_err_t bus_err = spi_bus_initialize(SPY_SD_SPI_HOST, &sd_buscfg, SPI_DMA_CH_AUTO);
  if (bus_err != ESP_OK && bus_err != ESP_ERR_INVALID_STATE) {
    return bus_err;
  }

  sdmmc_host_t host = SDSPI_HOST_DEFAULT();
  host.slot = SPY_SD_SPI_HOST;
  host.max_freq_khz = 4000; /* safe over jumper wires */

  sdspi_device_config_t slot_cfg = SDSPI_DEVICE_CONFIG_DEFAULT();
  slot_cfg.gpio_cs = PIN_SD_CS;
  slot_cfg.host_id = SPY_SD_SPI_HOST;

  esp_vfs_fat_sdmmc_mount_config_t mount_cfg = {
      .format_if_mount_failed = false,
      .max_files = 4,
      .allocation_unit_size = 16 * 1024,
  };

  esp_err_t err = esp_vfs_fat_sdspi_mount("/sd", &host, &slot_cfg, &mount_cfg,
                                          &s_card);
  if (err == ESP_OK) {
    s_mounted = true;
  }
  return err;
}

void sd_store_unmount(void) {
  if (!s_mounted) {
    return;
  }
  if (spy_spi_lock(200)) {
    esp_vfs_fat_sdcard_unmount("/sd", s_card);
    s_card = NULL;
    s_mounted = false;
    spy_spi_unlock();
  }
}

esp_err_t sd_store_append(const char *tag, const char *payload) {
  if (!tag) tag = "EVT";
  if (!payload) payload = "";

  uint8_t next[32];
  size_t out_len = 0;
  psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
  if (psa_hash_setup(&op, PSA_ALG_SHA_256) == PSA_SUCCESS) {
    psa_hash_update(&op, s_chain, sizeof(s_chain));
    psa_hash_update(&op, (const uint8_t *)tag, strlen(tag));
    psa_hash_update(&op, (const uint8_t *)payload, strlen(payload));
    psa_hash_finish(&op, next, sizeof(next), &out_len);
  } else {
    memset(next, 0, sizeof(next));
  }

  memcpy(s_chain, next, sizeof(s_chain));
  s_seq++;

  if (s_mounted && !subghz_jamming() && !s_burst_active && spy_spi_lock(100)) {
    FILE *f = fopen("/sd/spyscan_chain.jsonl", "a");
    if (f) {
      fprintf(f, "{\"seq\":%lu,\"tag\":\"%s\",\"data\":\"%s\",\"h\":\"",
              (unsigned long)s_seq, tag, payload);
      for (int i = 0; i < 8; i++) {
        fprintf(f, "%02x", s_chain[i]);
      }
      fprintf(f, "\"}\n");
      fclose(f);
    }
    spy_spi_unlock();
  }
  return ESP_OK;
}

esp_err_t sd_store_write_bundle(const char *meta_json) {
  if (!meta_json) meta_json = "{}";
  sd_store_append("BUNDLE", meta_json);

  uint8_t sig[64];
  size_t sig_len = 0;
  psa_hash_operation_t op512 = PSA_HASH_OPERATION_INIT;
  if (psa_hash_setup(&op512, PSA_ALG_SHA_512) == PSA_SUCCESS) {
    psa_hash_update(&op512, s_sign_seed, sizeof(s_sign_seed));
    psa_hash_update(&op512, s_chain, sizeof(s_chain));
    psa_hash_update(&op512, (const uint8_t *)meta_json, strlen(meta_json));
    psa_hash_finish(&op512, sig, sizeof(sig), &sig_len);
  } else {
    memset(sig, 0, sizeof(sig));
  }

  /* Try mounting SD strictly for capture/export when not jamming/bursting */
  bool temp_mounted = false;
  if (!s_mounted && !subghz_jamming() && !s_burst_active) {
    if (sd_store_mount() == ESP_OK) {
      temp_mounted = true;
    }
  }
  bool sd_written = false;
  if (s_mounted && spy_spi_lock(150)) {
    FILE *f = fopen("/sd/evidence_bundle.json", "w");
    if (f) {
      fprintf(f, "{\"seq\":%lu,\"chain\":\"", (unsigned long)s_seq);
      for (int i = 0; i < 32; i++) fprintf(f, "%02x", s_chain[i]);
      fprintf(f, "\",\"sig\":\"");
      for (int i = 0; i < 64; i++) fprintf(f, "%02x", sig[i]);
      fprintf(f, "\",\"meta\":%s}\n", meta_json);
      fclose(f);
      sd_written = true;
    }
    spy_spi_unlock();
  }
  if (temp_mounted) {
    sd_store_unmount();
  }

  sc_out("I,%lu,EVIDENCE,seq=%lu,chain=%02x%02x%02x%02x%02x%02x%02x%02x,"
         "sig=%02x%02x%02x%02x%02x%02x%02x%02x,sd=%d\n",
         (unsigned long)(esp_timer_get_time() / 1000), (unsigned long)s_seq,
         s_chain[0], s_chain[1], s_chain[2], s_chain[3], s_chain[4], s_chain[5],
         s_chain[6], s_chain[7], sig[0], sig[1], sig[2], sig[3], sig[4], sig[5],
         sig[6], sig[7], sd_written ? 1 : 0);
  return ESP_OK;
}
