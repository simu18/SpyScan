idf_component_register(SRCS "../../bringup/main/bringup.c"
                            "../../bringup/main/osd_draw.c"
                            "../../bringup/main/ui_manager.c"
                            "../../bringup/main/ir_probe.c"
                            "../../bringup/main/peer.c"
                            "../../bringup/main/optical.c"
                       INCLUDE_DIRS "../../bringup/main" "../../common"
                       PRIV_REQUIRES esp_lcd esp_driver_gpio esp_driver_spi esp_psram esp_timer spi_flash esp_driver_uart esp_driver_rmt esp_driver_ledc esp_wifi esp_event nvs_flash bt esp_driver_usb_serial_jtag)
