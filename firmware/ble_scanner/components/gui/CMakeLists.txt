idf_component_register(
    SRCS "gui.c"
    INCLUDE_DIRS "include"
    REQUIRES lvgl espressif__esp_lvgl_port freertos ble_scanner wifi_manager mqtt_publisher
)
