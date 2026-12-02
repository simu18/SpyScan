idf_component_register(SRCS "bringup.c" "osd_draw.c" "ui_manager.c" "ir_probe.c" "peer.c" "optical.c" "uart_rx.c" "report.c" "playbook.c"
                       INCLUDE_DIRS "." "../../common"
                       PRIV_REQUIRES esp_lcd esp_driver_gpio esp_driver_spi esp_psram esp_timer spi_flash esp_driver_uart esp_driver_rmt esp_driver_ledc esp_driver_usb_serial_jtag esp_adc)
