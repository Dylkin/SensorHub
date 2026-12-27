#include "bt06.h"

#include <limits.h>
#include <string.h>

#define BT06_AD_TYPE_MANUFACTURER 0xFF
#define BT06_SENSOR_ERROR         0xFE00

static uint16_t read_le16(const uint8_t *data)
{
    return (uint16_t)data[0] | ((uint16_t)data[1] << 8);
}

static uint32_t read_le32(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

static int16_t decode_temperature_centi_c(uint16_t raw, bool fahrenheit)
{
    int32_t deci_degrees = raw & 0x7FFF;
    if (raw & 0x8000) {
        deci_degrees = -deci_degrees;
    }

    int32_t centi_c = fahrenheit ? deci_degrees * 10 - 3200 : deci_degrees * 10;
    if (centi_c < INT16_MIN) {
        return INT16_MIN;
    }
    if (centi_c > INT16_MAX) {
        return INT16_MAX;
    }
    return (int16_t)centi_c;
}

static bool parse_manufacturer_data(const uint8_t *value, size_t value_len, bt06_data_t *out)
{
    if (value_len < BT06_MANUFACTURER_DATA_LEN ||
        value[0] != (BT06_MANUFACTURER_ID & 0xFF) ||
        value[1] != (BT06_MANUFACTURER_ID >> 8) ||
        value[2] != BT06_HARDWARE_TYPE) {
        return false;
    }

    memset(out, 0, sizeof(*out));
    out->valid = true;
    out->id = read_le32(&value[6]);
    out->firmware_type = value[3];
    out->firmware_version = value[4];
    out->battery_mv = ((uint16_t)value[13] + 200U) * 10U;
    out->device_status = value[14];
    out->alarm_status = value[15];
    out->sensor_status = value[16];

    uint8_t temperature_mode = out->sensor_status & 0x03;
    uint16_t raw_temperature = read_le16(&value[17]);
    if (temperature_mode != 0x03) {
        out->temperature_fault = raw_temperature == BT06_SENSOR_ERROR;
        out->has_temperature = !out->temperature_fault;
        if (out->has_temperature) {
            out->temperature_centi_c = decode_temperature_centi_c(raw_temperature,
                                                                    temperature_mode == 0x01);
        }
    }

    bool humidity_enabled = (out->sensor_status & 0x04) != 0;
    uint16_t raw_humidity = read_le16(&value[19]);
    if (humidity_enabled) {
        out->humidity_fault = raw_humidity == BT06_SENSOR_ERROR || raw_humidity > 1000;
        out->has_humidity = !out->humidity_fault;
        if (out->has_humidity) {
            out->humidity_centi_percent = raw_humidity * 10U;
        }
    }
    return true;
}

bool bt06_parse(const uint8_t *data, size_t len, bt06_data_t *out)
{
    if (!data || !out) {
        return false;
    }

    size_t pos = 0;
    while (pos + 2 <= len) {
        uint8_t field_len = data[pos];
        if (field_len == 0) {
            break;
        }
        if ((size_t)field_len + 1 > len - pos) {
            break;
        }

        uint8_t type = data[pos + 1];
        const uint8_t *value = &data[pos + 2];
        size_t value_len = field_len - 1;
        if (type == BT06_AD_TYPE_MANUFACTURER &&
            parse_manufacturer_data(value, value_len, out)) {
            return true;
        }
        pos += (size_t)field_len + 1;
    }
    return false;
}
