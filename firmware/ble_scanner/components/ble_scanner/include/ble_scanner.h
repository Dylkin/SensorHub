#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "eurosens_dts_bt.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BLE_SCANNER_MAX_DEVICES               40
#define BLE_SCANNER_MAX_SENSORS                8
#define BLE_SCANNER_TEMPERATURE_HISTORY_LEN    5
#define BLE_SCANNER_NAME_LEN                   33
#define BLE_SCANNER_ADDR_LEN      18
#define BLE_SCANNER_SERVICES_LEN  96

typedef enum {
    BLE_SCANNER_STATE_UNINITIALIZED = 0,
    BLE_SCANNER_STATE_STARTING,
    BLE_SCANNER_STATE_SCANNING,
    BLE_SCANNER_STATE_ERROR,
} ble_scanner_state_t;

typedef enum {
    BLE_SENSOR_EUROSENS_DTS_BT = 0,
    BLE_SENSOR_BT06,
} ble_sensor_type_t;

typedef struct {
    bool used;
    uint8_t addr[6];
    uint8_t addr_type;
    char address[BLE_SCANNER_ADDR_LEN];
    char name[BLE_SCANNER_NAME_LEN];
    int8_t rssi;
    uint8_t primary_phy;
    uint8_t secondary_phy;
    bool connectable;
    bool scannable;
    bool has_tx_power;
    int8_t tx_power;
    bool has_manufacturer;
    uint16_t manufacturer_id;
    char services[BLE_SCANNER_SERVICES_LEN];
    uint32_t reports;
    uint32_t last_seen_ms;
} ble_scanner_device_t;

typedef struct {
    bool valid;
    ble_sensor_type_t type;
    char address[BLE_SCANNER_ADDR_LEN];
    char serial[16];
    bool has_temperature;
    bool temperature_fault;
    int16_t temperature_centi_c;
    bool has_humidity;
    uint16_t humidity_centi_percent;
    bool humidity_fault;
    bool has_battery_percent;
    uint8_t battery_percent;
    bool has_battery_voltage;
    uint16_t battery_mv;
    bool fault;
    bool alarm;
    int8_t rssi;
    uint32_t last_seen_ms;
} ble_sensor_data_t;

typedef struct {
    ble_sensor_data_t data;
    int16_t temperature_history[BLE_SCANNER_TEMPERATURE_HISTORY_LEN];
    int64_t temperature_history_timestamps[BLE_SCANNER_TEMPERATURE_HISTORY_LEN];
    size_t temperature_history_count;
    float filtered_rssi;
    uint32_t message_number;
} ble_scanner_sensor_t;

/** Initialize Bluedroid and start continuous scanning on LE 1M and LE Coded PHY. */
esp_err_t ble_scanner_init(void);

/** Remove all discovered devices without stopping the radio. */
esp_err_t ble_scanner_clear(void);

/**
 * Copy a consistent, RSSI-sorted snapshot for the UI.
 * Returns the number of copied devices.
 */
size_t ble_scanner_snapshot(ble_scanner_device_t *out, size_t max_devices,
                            ble_scanner_state_t *state, uint32_t *revision);

/** Copy the most recently received Eurosens DTS BT measurement. */
bool ble_scanner_latest_eurosens(eurosens_dts_bt_data_t *out);

/** Copy Eurosens/BT06 sensors and their temperature/timestamp histories for the UI. */
size_t ble_scanner_sensor_snapshot(ble_scanner_sensor_t *out, size_t max_sensors);

#ifdef __cplusplus
}
#endif
