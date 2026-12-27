#include "eurosens_dts_bt.h"

#include <string.h>

static uint16_t read_be16(const uint8_t *data)
{
    return ((uint16_t)data[0] << 8) | (uint16_t)data[1];
}

static uint32_t read_be24(const uint8_t *data)
{
    return ((uint32_t)data[0] << 16) | ((uint32_t)data[1] << 8) | (uint32_t)data[2];
}

static uint32_t read_be32(const uint8_t *data)
{
    return ((uint32_t)data[0] << 24) | ((uint32_t)data[1] << 16) |
           ((uint32_t)data[2] << 8) | (uint32_t)data[3];
}

bool eurosens_dts_bt_parse(const uint8_t *data, size_t len, eurosens_dts_bt_data_t *out)
{
    if (!data || !out || len < EUROSENS_DTS_BT_PACKET_MIN_LEN ||
        data[12] != EUROSENS_DTS_BT_TYPE) {
        return false;
    }

    memset(out, 0, sizeof(*out));
    out->valid = true;
    for (size_t i = 0; i < 5; ++i) {
        out->uid = (out->uid << 8) | data[7 + i];
    }
    out->serial_number = read_be24(&data[13]);
    out->message_number = read_be32(&data[16]);
    out->status = read_be16(&data[20]);
    out->temperature_centi_c = (int16_t)read_be16(&data[22]);
    out->humidity_centi_percent = read_be16(&data[24]);
    out->has_humidity = out->humidity_centi_percent > 0 &&
                        out->humidity_centi_percent <= 10000;
    out->pressure_centi_kpa = read_be16(&data[26]);
    out->illumination_deci_lux = read_be16(&data[28]);
    out->battery_percent = data[30];
    return true;
}
