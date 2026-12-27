idf_component_register(
    SRCS "mqtt_publisher.c"
    INCLUDE_DIRS "include"
    REQUIRES mqtt esp_netif esp_wifi esp_hw_support wifi_manager
    EMBED_TXTFILES "ca.crt"
)
