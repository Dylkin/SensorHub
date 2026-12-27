#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EUROSENS_DTS_BT_PACKET_MIN_LEN 31
#define EUROSENS_DTS_BT_TYPE           0xD7

#define EUROSENS_DTS_BT_STATUS_LOCKED          (1U << 0)
#define EUROSENS_DTS_BT_STATUS_1WIRE_ERROR     (1U << 1)
#define EUROSENS_DTS_BT_STATUS_I2C_ERROR       (1U << 2)
#define EUROSENS_DTS_BT_STATUS_SPI_ERROR       (1U << 3)
#define EUROSENS_DTS_BT_STATUS_TEMP_ABOVE_MAX  (1U << 8)
#define EUROSENS_DTS_BT_STATUS_TEMP_BELOW_MIN  (1U << 9)
#define EUROSENS_DTS_BT_STATUS_TEMP_IN_RANGE   (1U << 10)

typedef struct {
    bool valid;
    char address[18];
    uint64_t uid;
    uint32_t serial_number;
    uint32_t message_number;
    uint16_t status;
    int16_t temperature_centi_c;
    bool has_humidity;
    uint16_t humidity_centi_percent;
    uint16_t pressure_centi_kpa;
    uint16_t illumination_deci_lux;
    uint8_t battery_percent;
    int8_t rssi;
    uint32_t last_seen_ms;
} eurosens_dts_bt_data_t;

/** Parse a raw BLE advertising packet according to Eurosens DTS BT manual v1.2. */
bool eurosens_dts_bt_parse(const uint8_t *data, size_t len, eurosens_dts_bt_data_t *out);

#ifdef __cplusplus
}
#endif
