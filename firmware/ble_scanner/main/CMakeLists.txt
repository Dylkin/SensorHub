idf_component_register(
    SRCS "app_main.c"
    INCLUDE_DIRS "."
    REQUIRES ble_scanner gui wifi_manager mqtt_publisher esp_lcd_touch_cst826 esp_lcd_st7796u
             esp_lcd_exio_pcf8574 driver nvs_flash lvgl espressif__esp_lvgl_port
)
