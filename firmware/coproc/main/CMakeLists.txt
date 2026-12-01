idf_component_register(SRCS "sniffer.c" "spi_bus.c" "cc1101.c" "sx1278.c" "sd_store.c" "camfingerprint.c" "subghz_ops.c" "spyscan_offense.c" "ble_spam.c"
                       "wifi_advanced.c" "seqwatch.c" "selfdetect.c" "ftm_ranger.c" "csi_vitals.c" "findmy.c" "selftest.c"
                       "ook_decode.c" "ble_enum.c" "evil_twin.c"
                       INCLUDE_DIRS "." "../../common"
                       PRIV_REQUIRES esp_wifi esp_event esp_timer nvs_flash esp_driver_usb_serial_jtag esp_driver_gpio esp_driver_spi esp_driver_uart esp_driver_rmt bt mbedtls esp_http_server fatfs sdmmc)

target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=ieee80211_raw_frame_sanity_check")
