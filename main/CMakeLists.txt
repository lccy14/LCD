idf_component_register(SRCS "usb_ncm.c" "voice_tts.c" "voice_asr.c" "mic_rec.c" "ai_chat.c" "usb_msc.c" "usb_uac.c" "usb_cdc.c" "lv_pinyin_dict_cn.c" "minimp3_impl.c" "audio_player.c" "media.c" "file_mgr.c" "sd_card.c" "ble_scan.c" "alarm.c" "app_icons.c" "bg_home.c" "lv_font_degree_16.c" "pc_mon.c" "lv_font_cn_16.c" "weather.c" "time_sync.c" "wifi_scan.c" "ft6336.c" "main.c" "ui.c" "lvgl_port.c" "snake.c" "snake_sprites.c" "../lcd/lcd.c" "../lcd/lcd_init.c" "../lcd/delay.c"
                    INCLUDE_DIRS "." "../lcd"
                    REQUIRES lvgl esp_driver_gpio esp_lcd esp_timer esp_driver_i2c esp_driver_ledc esp_driver_i2s
                              esp_wifi esp_netif esp_event nvs_flash lwip
                              esp_http_client esp-tls mbedtls bt
                              fatfs sdmmc esp_driver_sdmmc esp_tinyusb usb_device_uac
                              esp_driver_tsens spi_flash esp_partition)
