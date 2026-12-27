#include "ble_scanner.h"

#include "bt06.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "BLE_SCANNER";

static SemaphoreHandle_t s_lock;
static ble_scanner_device_t s_devices[BLE_SCANNER_MAX_DEVICES];
static eurosens_dts_bt_data_t s_latest_eurosens;
static ble_scanner_sensor_t s_sensors[BLE_SCANNER_MAX_SENSORS];
static ble_scanner_state_t s_state = BLE_SCANNER_STATE_UNINITIALIZED;
static uint32_t s_revision;

typedef struct {
    bool has_name;
    bool complete_name;
    char name[BLE_SCANNER_NAME_LEN];
    bool has_tx_power;
    int8_t tx_power;
    bool has_manufacturer;
    uint16_t manufacturer_id;
    char services[BLE_SCANNER_SERVICES_LEN];
} adv_info_t;

static uint32_t millis_now(void)
{
    return xTaskGetTickCount() * portTICK_PERIOD_MS;
}

static void format_address(const uint8_t *addr, char *out, size_t out_size)
{
    snprintf(out, out_size, "%02X:%02X:%02X:%02X:%02X:%02X",
             addr[0], addr[1], addr[2], addr[3], addr[4], addr[5]);
}

static void copy_printable_name(char *dst, size_t dst_size,
                                const uint8_t *src, size_t src_len)
{
    size_t out = 0;
    size_t limit = src_len < dst_size - 1 ? src_len : dst_size - 1;

    for (size_t i = 0; i < limit; ++i) {
        uint8_t c = src[i];
        dst[out++] = (c >= 32 && c <= 126) ? (char)c : '?';
    }
    dst[out] = '\0';
}

static void append_service(adv_info_t *info, const char *text)
{
    size_t used = strlen(info->services);
    if (used >= sizeof(info->services) - 1) {
        return;
    }
    snprintf(info->services + used, sizeof(info->services) - used,
             "%s%s", used ? ", " : "", text);
}

static void parse_advertising(const uint8_t *data, size_t len, adv_info_t *info)
{
    size_t pos = 0;

    while (data && pos + 2 <= len) {
        uint8_t field_len = data[pos];
        if (field_len == 0) {
            break;
        }
        if ((size_t)field_len + 1 > len - pos) {
            ESP_LOGD(TAG, "Ignoring malformed advertising field");
            break;
        }

        uint8_t type = data[pos + 1];
        const uint8_t *value = &data[pos + 2];
        size_t value_len = field_len - 1;

        switch (type) {
        case ESP_BLE_AD_TYPE_NAME_CMPL:
        case ESP_BLE_AD_TYPE_NAME_SHORT:
            if (value_len > 0 && (type == ESP_BLE_AD_TYPE_NAME_CMPL || !info->complete_name)) {
                copy_printable_name(info->name, sizeof(info->name), value, value_len);
                info->has_name = info->name[0] != '\0';
                info->complete_name = type == ESP_BLE_AD_TYPE_NAME_CMPL;
            }
            break;
        case ESP_BLE_AD_TYPE_TX_PWR:
            if (value_len >= 1) {
                info->tx_power = (int8_t)value[0];
                info->has_tx_power = true;
            }
            break;
        case ESP_BLE_AD_MANUFACTURER_SPECIFIC_TYPE:
            if (value_len >= 2 && !info->has_manufacturer) {
                info->manufacturer_id = (uint16_t)value[0] | ((uint16_t)value[1] << 8);
                info->has_manufacturer = true;
            }
            break;
        case ESP_BLE_AD_TYPE_16SRV_PART:
        case ESP_BLE_AD_TYPE_16SRV_CMPL:
            for (size_t i = 0; i + 1 < value_len; i += 2) {
                char uuid[8];
                snprintf(uuid, sizeof(uuid), "%04X",
                         (uint16_t)value[i] | ((uint16_t)value[i + 1] << 8));
                append_service(info, uuid);
            }
            break;
        case ESP_BLE_AD_TYPE_32SRV_PART:
        case ESP_BLE_AD_TYPE_32SRV_CMPL:
            for (size_t i = 0; i + 3 < value_len; i += 4) {
                char uuid[12];
                uint32_t uuid32 = (uint32_t)value[i] | ((uint32_t)value[i + 1] << 8) |
                                  ((uint32_t)value[i + 2] << 16) | ((uint32_t)value[i + 3] << 24);
                snprintf(uuid, sizeof(uuid), "%08lX", (unsigned long)uuid32);
                append_service(info, uuid);
            }
            break;
        case ESP_BLE_AD_TYPE_128SRV_PART:
        case ESP_BLE_AD_TYPE_128SRV_CMPL:
            if (value_len >= 16) {
                append_service(info, "128-bit UUID");
            }
            break;
        default:
            break;
        }

        pos += (size_t)field_len + 1;
    }
}

static bool same_device(const ble_scanner_device_t *device,
                        const uint8_t *addr, uint8_t addr_type)
{
    return device->used && device->addr_type == addr_type &&
           memcmp(device->addr, addr, sizeof(device->addr)) == 0;
}

static void update_sensor_history(const ble_sensor_data_t *sensor, uint32_t message_number,
                                  bool *new_measurement)
{
    int index = -1;
    int free_index = -1;
    int oldest_index = 0;

    for (int i = 0; i < BLE_SCANNER_MAX_SENSORS; ++i) {
        if (s_sensors[i].data.valid &&
            strcmp(s_sensors[i].data.address, sensor->address) == 0) {
            index = i;
            break;
        }
        if (!s_sensors[i].data.valid && free_index < 0) {
            free_index = i;
        }
        if (!s_sensors[i].data.valid ||
            s_sensors[i].data.last_seen_ms < s_sensors[oldest_index].data.last_seen_ms) {
            oldest_index = i;
        }
    }

    if (index < 0) {
        index = free_index >= 0 ? free_index : oldest_index;
        memset(&s_sensors[index], 0, sizeof(s_sensors[index]));
        s_sensors[index].filtered_rssi = sensor->rssi;
    }

    ble_scanner_sensor_t *record = &s_sensors[index];
    *new_measurement = !record->data.valid || sensor->type == BLE_SENSOR_BT06 ||
                       (sensor->type == BLE_SENSOR_EUROSENS_DTS_BT &&
                        record->message_number != message_number);
    if (*new_measurement) {
        if (record->data.valid) {
            record->filtered_rssi = 0.65f * record->filtered_rssi + 0.35f * sensor->rssi;
        }

        if (sensor->has_temperature) {
            int64_t timestamp = (int64_t)time(NULL);
            if (timestamp < 1577836800) {
                timestamp = 0; /* SNTP has not synchronized the clock yet. */
            }

            size_t history_index;
            if (record->temperature_history_count < BLE_SCANNER_TEMPERATURE_HISTORY_LEN) {
                history_index = record->temperature_history_count++;
            } else {
                memmove(record->temperature_history, record->temperature_history + 1,
                        (BLE_SCANNER_TEMPERATURE_HISTORY_LEN - 1) *
                            sizeof(record->temperature_history[0]));
                memmove(record->temperature_history_timestamps,
                        record->temperature_history_timestamps + 1,
                        (BLE_SCANNER_TEMPERATURE_HISTORY_LEN - 1) *
                            sizeof(record->temperature_history_timestamps[0]));
                history_index = BLE_SCANNER_TEMPERATURE_HISTORY_LEN - 1;
            }
            record->temperature_history[history_index] = sensor->temperature_centi_c;
            record->temperature_history_timestamps[history_index] = timestamp;
        }
    }

    record->message_number = message_number;
    record->data = *sensor;
}

static void update_device(const esp_ble_gap_ext_adv_report_t *report)
{
    adv_info_t info = {0};
    parse_advertising(report->adv_data, report->adv_data_len, &info);

    eurosens_dts_bt_data_t sensor;
    bool is_eurosens = eurosens_dts_bt_parse(report->adv_data, report->adv_data_len, &sensor);
    bt06_data_t bt06;
    bool is_bt06 = !is_eurosens && bt06_parse(report->adv_data, report->adv_data_len, &bt06);

    if (!info.has_tx_power && report->tx_power != EXT_ADV_TX_PWR_NO_PREFERENCE) {
        info.tx_power = (int8_t)report->tx_power;
        info.has_tx_power = true;
    }

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(50)) != pdTRUE) {
        ESP_LOGW(TAG, "Device table lock timeout");
        return;
    }

    int index = -1;
    int free_index = -1;
    int oldest_index = 0;
    uint32_t now = millis_now();

    for (int i = 0; i < BLE_SCANNER_MAX_DEVICES; ++i) {
        if (same_device(&s_devices[i], report->addr, report->addr_type)) {
            index = i;
            break;
        }
        if (!s_devices[i].used && free_index < 0) {
            free_index = i;
        }
        if (!s_devices[i].used ||
            (uint32_t)(now - s_devices[i].last_seen_ms) >
            (uint32_t)(now - s_devices[oldest_index].last_seen_ms)) {
            oldest_index = i;
        }
    }

    bool is_new = index < 0;
    if (is_new) {
        index = free_index >= 0 ? free_index : oldest_index;
        memset(&s_devices[index], 0, sizeof(s_devices[index]));
        s_devices[index].used = true;
        memcpy(s_devices[index].addr, report->addr, sizeof(s_devices[index].addr));
        s_devices[index].addr_type = report->addr_type;
        format_address(report->addr, s_devices[index].address,
                       sizeof(s_devices[index].address));
    }

    ble_scanner_device_t *device = &s_devices[index];
    device->rssi = report->rssi;
    device->primary_phy = report->primary_phy;
    device->secondary_phy = report->secondly_phy;
    device->last_seen_ms = now;
    device->reports++;

    if (report->event_type & ESP_BLE_GAP_SET_EXT_ADV_PROP_LEGACY) {
        device->connectable |= report->event_type == ESP_BLE_LEGACY_ADV_TYPE_IND ||
                               report->event_type == ESP_BLE_LEGACY_ADV_TYPE_DIRECT_IND ||
                               report->event_type == ESP_BLE_LEGACY_ADV_TYPE_SCAN_RSP_TO_ADV_IND;
        device->scannable |= report->event_type == ESP_BLE_LEGACY_ADV_TYPE_IND ||
                             report->event_type == ESP_BLE_LEGACY_ADV_TYPE_SCAN_IND ||
                             report->event_type == ESP_BLE_LEGACY_ADV_TYPE_SCAN_RSP_TO_ADV_IND ||
                             report->event_type == ESP_BLE_LEGACY_ADV_TYPE_SCAN_RSP_TO_ADV_SCAN_IND;
    } else {
        device->connectable |= (report->event_type & ESP_BLE_GAP_SET_EXT_ADV_PROP_CONNECTABLE) != 0;
        device->scannable |= (report->event_type & ESP_BLE_GAP_SET_EXT_ADV_PROP_SCANNABLE) != 0;
    }

    if (info.has_name) {
        strncpy(device->name, info.name, sizeof(device->name) - 1);
        device->name[sizeof(device->name) - 1] = '\0';
    }
    if (info.services[0]) {
        strncpy(device->services, info.services, sizeof(device->services) - 1);
        device->services[sizeof(device->services) - 1] = '\0';
    }
    if (info.has_tx_power) {
        device->has_tx_power = true;
        device->tx_power = info.tx_power;
    }
    if (info.has_manufacturer) {
        device->has_manufacturer = true;
        device->manufacturer_id = info.manufacturer_id;
    }

    bool new_sensor_measurement = false;
    if (is_eurosens) {
        format_address(report->addr, sensor.address, sizeof(sensor.address));
        sensor.rssi = report->rssi;
        sensor.last_seen_ms = now;

        ble_sensor_data_t common = {
            .valid = true,
            .type = BLE_SENSOR_EUROSENS_DTS_BT,
            .has_temperature = true,
            .temperature_centi_c = sensor.temperature_centi_c,
            .has_humidity = sensor.has_humidity,
            .humidity_centi_percent = sensor.humidity_centi_percent,
            .has_battery_percent = true,
            .battery_percent = sensor.battery_percent,
            .fault = sensor.status != 0,
            .rssi = sensor.rssi,
            .last_seen_ms = now,
        };
        strcpy(common.address, sensor.address);
        snprintf(common.serial, sizeof(common.serial), "%lu",
                 (unsigned long)sensor.serial_number);
        update_sensor_history(&common, sensor.message_number, &new_sensor_measurement);
        s_latest_eurosens = sensor;
    } else if (is_bt06) {
        ble_sensor_data_t common = {
            .valid = true,
            .type = BLE_SENSOR_BT06,
            .has_temperature = bt06.has_temperature,
            .temperature_fault = bt06.temperature_fault,
            .temperature_centi_c = bt06.temperature_centi_c,
            .has_humidity = bt06.has_humidity,
            .humidity_centi_percent = bt06.humidity_centi_percent,
            .humidity_fault = bt06.humidity_fault,
            .has_battery_voltage = true,
            .battery_mv = bt06.battery_mv,
            .fault = bt06.temperature_fault || bt06.humidity_fault,
            .alarm = bt06.alarm_status != 0,
            .rssi = report->rssi,
            .last_seen_ms = now,
        };
        format_address(report->addr, common.address, sizeof(common.address));
        snprintf(common.serial, sizeof(common.serial), "%08lX", (unsigned long)bt06.id);
        update_sensor_history(&common, 0, &new_sensor_measurement);
    }

    s_revision++;
    xSemaphoreGive(s_lock);

    if (new_sensor_measurement && is_eurosens) {
        ESP_LOGI(TAG,
                 "Eurosens DTS BT %s: message %lu, temperature raw %d, battery %u%%, status 0x%04X",
                 sensor.address, (unsigned long)sensor.message_number,
                 sensor.temperature_centi_c, sensor.battery_percent, sensor.status);
    } else if (new_sensor_measurement && is_bt06) {
        ESP_LOGI(TAG,
                 "BT06 ID %08lX: temperature %d cC, humidity %u c%%, battery %u mV, alarm 0x%02X",
                 (unsigned long)bt06.id, bt06.temperature_centi_c,
                 bt06.humidity_centi_percent, bt06.battery_mv, bt06.alarm_status);
    }

    if (is_new) {
        ESP_LOGI(TAG, "Found %s [%s], RSSI %d dBm, primary PHY %u",
                 device->address, info.has_name ? device->name : "no name",
                 device->rssi, device->primary_phy);
    }
}

static void gap_event_handler(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param)
{
    switch (event) {
    case ESP_GAP_BLE_SET_EXT_SCAN_PARAMS_COMPLETE_EVT:
        if (param->set_ext_scan_params.status == ESP_BT_STATUS_SUCCESS) {
            esp_err_t ret = esp_ble_gap_start_ext_scan(0, 0);
            if (ret != ESP_OK) {
                ESP_LOGE(TAG, "Cannot start extended scan: %s", esp_err_to_name(ret));
                s_state = BLE_SCANNER_STATE_ERROR;
            }
        } else {
            ESP_LOGE(TAG, "Extended scan parameters rejected: %d",
                     param->set_ext_scan_params.status);
            s_state = BLE_SCANNER_STATE_ERROR;
        }
        break;
    case ESP_GAP_BLE_EXT_SCAN_START_COMPLETE_EVT:
        if (param->ext_scan_start.status == ESP_BT_STATUS_SUCCESS) {
            s_state = BLE_SCANNER_STATE_SCANNING;
            ESP_LOGI(TAG, "Continuous LE 1M + LE Coded scan started");
        } else {
            ESP_LOGE(TAG, "Extended scan start failed: %d", param->ext_scan_start.status);
            s_state = BLE_SCANNER_STATE_ERROR;
        }
        s_revision++;
        break;
    case ESP_GAP_BLE_EXT_ADV_REPORT_EVT:
        update_device(&param->ext_adv_report.params);
        break;
    case ESP_GAP_BLE_EXT_SCAN_STOP_COMPLETE_EVT:
        if (s_state != BLE_SCANNER_STATE_ERROR) {
            s_state = BLE_SCANNER_STATE_STARTING;
        }
        s_revision++;
        break;
    default:
        break;
    }
}

esp_err_t ble_scanner_init(void)
{
    if (s_state != BLE_SCANNER_STATE_UNINITIALIZED) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            return ESP_ERR_NO_MEM;
        }
    }

    s_state = BLE_SCANNER_STATE_STARTING;
    esp_err_t ret = esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT);
    if (ret != ESP_OK) {
        goto fail;
    }

    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ret = esp_bt_controller_init(&bt_cfg);
    if (ret != ESP_OK) {
        goto fail;
    }
    ret = esp_bt_controller_enable(ESP_BT_MODE_BLE);
    if (ret != ESP_OK) {
        goto fail;
    }
    ret = esp_bluedroid_init();
    if (ret != ESP_OK) {
        goto fail;
    }
    ret = esp_bluedroid_enable();
    if (ret != ESP_OK) {
        goto fail;
    }
    ret = esp_ble_gap_register_callback(gap_event_handler);
    if (ret != ESP_OK) {
        goto fail;
    }

    static const esp_ble_ext_scan_params_t scan_params = {
        .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
        .filter_policy = BLE_SCAN_FILTER_ALLOW_ALL,
        .scan_duplicate = BLE_SCAN_DUPLICATE_DISABLE,
        .cfg_mask = ESP_BLE_GAP_EXT_SCAN_CFG_UNCODE_MASK | ESP_BLE_GAP_EXT_SCAN_CFG_CODE_MASK,
        .uncoded_cfg = {
            .scan_type = BLE_SCAN_TYPE_ACTIVE,
            .scan_interval = 0x60,
            .scan_window = 0x60,
        },
        .coded_cfg = {
            .scan_type = BLE_SCAN_TYPE_ACTIVE,
            .scan_interval = 0x60,
            .scan_window = 0x60,
        },
    };

    ret = esp_ble_gap_set_ext_scan_params(&scan_params);
    if (ret != ESP_OK) {
        goto fail;
    }
    ESP_LOGI(TAG, "BLE scanner initialized");
    return ESP_OK;

fail:
    s_state = BLE_SCANNER_STATE_ERROR;
    s_revision++;
    ESP_LOGE(TAG, "BLE initialization failed: %s", esp_err_to_name(ret));
    return ret;
}

esp_err_t ble_scanner_clear(void)
{
    if (!s_lock) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    memset(s_devices, 0, sizeof(s_devices));
    memset(&s_latest_eurosens, 0, sizeof(s_latest_eurosens));
    memset(s_sensors, 0, sizeof(s_sensors));
    s_revision++;
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

static int compare_devices(const void *lhs, const void *rhs)
{
    const ble_scanner_device_t *a = lhs;
    const ble_scanner_device_t *b = rhs;
    if (a->rssi != b->rssi) {
        return (int)b->rssi - (int)a->rssi;
    }
    return strcmp(a->address, b->address);
}

size_t ble_scanner_snapshot(ble_scanner_device_t *out, size_t max_devices,
                            ble_scanner_state_t *state, uint32_t *revision)
{
    if (!out || max_devices == 0 || !s_lock) {
        return 0;
    }

    size_t count = 0;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        for (size_t i = 0; i < BLE_SCANNER_MAX_DEVICES && count < max_devices; ++i) {
            if (s_devices[i].used) {
                out[count++] = s_devices[i];
            }
        }
        if (state) {
            *state = s_state;
        }
        if (revision) {
            *revision = s_revision;
        }
        xSemaphoreGive(s_lock);
    }

    qsort(out, count, sizeof(out[0]), compare_devices);
    return count;
}

bool ble_scanner_latest_eurosens(eurosens_dts_bt_data_t *out)
{
    if (!out || !s_lock) {
        return false;
    }

    bool valid = false;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        *out = s_latest_eurosens;
        valid = out->valid;
        xSemaphoreGive(s_lock);
    }
    return valid;
}

size_t ble_scanner_sensor_snapshot(ble_scanner_sensor_t *out, size_t max_sensors)
{
    if (!out || max_sensors == 0 || !s_lock) {
        return 0;
    }

    size_t count = 0;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        for (size_t i = 0; i < BLE_SCANNER_MAX_SENSORS && count < max_sensors; ++i) {
            if (s_sensors[i].data.valid) {
                out[count++] = s_sensors[i];
            }
        }
        xSemaphoreGive(s_lock);
    }
    return count;
}
