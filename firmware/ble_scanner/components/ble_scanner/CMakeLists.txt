idf_component_register(
    SRCS "ble_scanner.c" "eurosens_dts_bt.c" "bt06.c"
    INCLUDE_DIRS "include"
    REQUIRES bt freertos
)
