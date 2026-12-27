#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BT06_MANUFACTURER_ID       0xFF23
#define BT06_HARDWARE_TYPE         0x09
#define BT06_MANUFACTURER_DATA_LEN 26

typedef struct {
    bool valid;
    uint32_t id;
    uint8_t firmware_type;
    uint8_t firmware_version;
    uint16_t battery_mv;
    uint8_t device_status;
    uint8_t alarm_status;
    uint8_t sensor_status;
    bool has_temperature;
    bool temperature_fault;
    int16_t temperature_centi_c;
    bool has_humidity;
    bool humidity_fault;
    uint16_t humidity_centi_percent;
} bt06_data_t;

/** Parse BT06 manufacturer data from a raw BLE advertising PDU (protocol v1.4). */
bool bt06_parse(const uint8_t *data, size_t len, bt06_data_t *out);

#ifdef __cplusplus
}
#endif
