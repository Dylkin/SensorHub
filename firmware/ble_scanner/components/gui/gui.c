#include "gui.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ble_scanner.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mqtt_publisher.h"
#include "wifi_manager.h"

static const char *TAG = "BLE_GUI";

#define SENSOR_AUTO_SWITCH_MS 10000U

static lv_obj_t *s_root;
static lv_obj_t *s_scanner_page;
static lv_obj_t *s_wifi_page;
static lv_obj_t *s_sensor_page;
static lv_obj_t *s_scanner_tab;
static lv_obj_t *s_wifi_tab;
static lv_obj_t *s_sensor_tab;
static lv_obj_t *s_status;
static lv_obj_t *s_device_list;
static lv_obj_t *s_details;
static lv_obj_t *s_details_name;
static lv_obj_t *s_details_text;

static lv_obj_t *s_wifi_status;
static lv_obj_t *s_wifi_list;
static lv_obj_t *s_wifi_form;
static lv_obj_t *s_wifi_form_ssid;
static lv_obj_t *s_wifi_form_status;
static lv_obj_t *s_wifi_password;
static lv_obj_t *s_wifi_keyboard;
static lv_obj_t *s_wifi_connect;
static lv_obj_t *s_data_interval;
static lv_obj_t *s_mqtt_password;
static lv_obj_t *s_mqtt_keyboard;
static lv_obj_t *s_mqtt_panel;
static lv_obj_t *s_mqtt_status;
static lv_obj_t *s_mqtt_details;

static lv_obj_t *s_sensor_status;
static lv_obj_t *s_sensor_serial;
static lv_obj_t *s_sensor_temperature;
static lv_obj_t *s_sensor_humidity;
static lv_obj_t *s_sensor_battery;
static lv_obj_t *s_sensor_distance;
static lv_obj_t *s_sensor_details;
static lv_obj_t *s_sensor_chart;
static lv_chart_series_t *s_sensor_chart_series;
static lv_obj_t *s_sensor_chart_times;

static ble_scanner_device_t s_devices[BLE_SCANNER_MAX_DEVICES];
static size_t s_device_count;
static uint32_t s_last_revision = UINT32_MAX;
static bool s_force_refresh = true;
static int s_current_page;

static wifi_manager_network_t s_wifi_networks[WIFI_MANAGER_MAX_NETWORKS];
static size_t s_wifi_network_count;
static wifi_manager_status_t s_wifi_manager_status;
static char s_selected_ssid[WIFI_MANAGER_SSID_LEN];
static bool s_selected_secured;
static bool s_wifi_connect_attempt;
static uint32_t s_data_send_interval_min = 1;

static ble_scanner_sensor_t s_sensors[BLE_SCANNER_MAX_SENSORS];
static size_t s_sensor_count;
static size_t s_sensor_index;
static uint32_t s_sensor_last_switch_ms;

static const char *address_type_name(uint8_t type)
{
    switch (type) {
    case 0: return "Public";
    case 1: return "Random";
    case 2: return "RPA / Public";
    case 3: return "RPA / Random";
    default: return "Unknown";
    }
}

static const char *phy_name(uint8_t phy)
{
    switch (phy) {
    case 1: return "1M";
    case 2: return "2M";
    case 3: return "Coded";
    default: return "None";
    }
}

static lv_color_t rssi_color(int8_t rssi)
{
    if (rssi >= -60) {
        return lv_color_hex(0x35D07F);
    }
    if (rssi >= -75) {
        return lv_color_hex(0xF5B942);
    }
    return lv_color_hex(0xF07178);
}

static void close_details_cb(lv_event_t *event)
{
    LV_UNUSED(event);
    lv_obj_add_flag(s_details, LV_OBJ_FLAG_HIDDEN);
}

static void device_clicked_cb(lv_event_t *event)
{
    size_t index = (size_t)(intptr_t)lv_event_get_user_data(event);
    if (index >= s_device_count) {
        return;
    }

    const ble_scanner_device_t *device = &s_devices[index];
    uint32_t now_ms = xTaskGetTickCount() * portTICK_PERIOD_MS;
    uint32_t age_s = (now_ms - device->last_seen_ms) / 1000;

    lv_label_set_text(s_details_name,
                      device->name[0] ? device->name : "Unnamed device");

    char tx_power[24];
    char manufacturer[32];
    if (device->has_tx_power) {
        snprintf(tx_power, sizeof(tx_power), "%d dBm", device->tx_power);
    } else {
        strcpy(tx_power, "Not reported");
    }
    if (device->has_manufacturer) {
        snprintf(manufacturer, sizeof(manufacturer), "0x%04X", device->manufacturer_id);
    } else {
        strcpy(manufacturer, "Not reported");
    }

    char text[720];
    snprintf(text, sizeof(text),
             "Address: %s\n"
             "Address type: %s\n"
             "RSSI: %d dBm\n"
             "Primary PHY: %s\n"
             "Secondary PHY: %s\n"
             "Connectable: %s\n"
             "Scannable: %s\n"
             "TX power: %s\n"
             "Services: %s\n"
             "Manufacturer: %s\n"
             "Reports: %lu\n"
             "Last seen: %lu s ago",
             device->address,
             address_type_name(device->addr_type),
             device->rssi,
             phy_name(device->primary_phy),
             phy_name(device->secondary_phy),
             device->connectable ? "Yes" : "No",
             device->scannable ? "Yes" : "No",
             tx_power,
             device->services[0] ? device->services : "Not reported",
             manufacturer,
             (unsigned long)device->reports,
             (unsigned long)age_s);

    lv_label_set_text(s_details_text, text);
    lv_obj_clear_flag(s_details, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_details);
}

static void clear_clicked_cb(lv_event_t *event)
{
    LV_UNUSED(event);
    esp_err_t ret = ble_scanner_clear();
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Cannot clear devices: %s", esp_err_to_name(ret));
    }
    s_force_refresh = true;
}

static void set_nav_button_style(lv_obj_t *button, bool active)
{
    lv_obj_set_style_bg_color(button, lv_color_hex(active ? 0x246BFD : 0x1B2940),
                              LV_PART_MAIN);
    lv_obj_set_style_text_color(button, lv_color_hex(active ? 0xFFFFFF : 0x91A4BC),
                                LV_PART_MAIN);
}

static void show_page(int page)
{
    s_current_page = page;
    lv_obj_add_flag(s_scanner_page, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_wifi_page, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_sensor_page, LV_OBJ_FLAG_HIDDEN);
    if (s_mqtt_keyboard) {
        lv_obj_add_flag(s_mqtt_keyboard, LV_OBJ_FLAG_HIDDEN);
    }

    if (page == 1) {
        lv_obj_clear_flag(s_wifi_page, LV_OBJ_FLAG_HIDDEN);
        wifi_manager_start_scan();
    } else if (page == 2) {
        lv_obj_clear_flag(s_sensor_page, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(s_scanner_page, LV_OBJ_FLAG_HIDDEN);
    }
    set_nav_button_style(s_scanner_tab, page == 0);
    set_nav_button_style(s_wifi_tab, page == 1);
    set_nav_button_style(s_sensor_tab, page == 2);
    s_force_refresh = true;
}

static void show_page_cb(lv_event_t *event)
{
    show_page((int)(intptr_t)lv_event_get_user_data(event));
}

static void add_device_button(const ble_scanner_device_t *device, size_t index)
{
    lv_obj_t *button = lv_list_add_btn(s_device_list, NULL, "");
    lv_obj_set_width(button, lv_pct(100));
    lv_obj_set_height(button, 64);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x1B2940), LV_PART_MAIN);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x294667), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(button, lv_color_hex(0x31465F), LV_PART_MAIN);
    lv_obj_set_style_radius(button, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_all(button, 8, LV_PART_MAIN);

    lv_obj_t *name = lv_obj_get_child(button, 0);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    lv_label_set_text(name, device->name[0] ? device->name : "Unnamed device");
    lv_obj_set_width(name, 400);
    lv_obj_set_style_text_font(name, &lv_font_montserrat_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(name, lv_color_hex(0xF3F7FC), LV_PART_MAIN);
    lv_obj_align(name, LV_ALIGN_TOP_LEFT, 0, 0);

    char line[96];
    snprintf(line, sizeof(line), "%s  |  %d dBm  |  %s",
             device->address, device->rssi, phy_name(device->primary_phy));
    lv_obj_t *info = lv_label_create(button);
    lv_label_set_text(info, line);
    lv_obj_set_style_text_font(info, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_style_text_color(info, rssi_color(device->rssi), LV_PART_MAIN);
    lv_obj_align(info, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    lv_obj_add_event_cb(button, device_clicked_cb, LV_EVENT_CLICKED, (void *)(intptr_t)index);
}

static void rebuild_list(void)
{
    lv_obj_clean(s_device_list);

    if (s_device_count == 0) {
        lv_obj_t *empty = lv_list_add_btn(s_device_list, NULL, "Waiting for BLE advertisements...");
        lv_obj_set_style_bg_color(empty, lv_color_hex(0x111B2D), LV_PART_MAIN);
        lv_obj_set_style_text_color(empty, lv_color_hex(0x91A4BC), LV_PART_MAIN);
        lv_obj_set_style_text_font(empty, &lv_font_montserrat_14, LV_PART_MAIN);
        lv_obj_clear_flag(empty, LV_OBJ_FLAG_CLICKABLE);
        return;
    }

    for (size_t i = 0; i < s_device_count; ++i) {
        add_device_button(&s_devices[i], i);
    }
}

static void format_temperature(char *out, size_t out_size, int temperature)
{
    snprintf(out, out_size, "%s%d.%02d",
             temperature < 0 ? "-" : "", abs(temperature) / 100, abs(temperature) % 100);
}

static void sensor_chart_draw_cb(lv_event_t *event)
{
    lv_obj_draw_part_dsc_t *dsc = lv_event_get_draw_part_dsc(event);
    if (!dsc || !dsc->draw_ctx || dsc->type != LV_CHART_DRAW_PART_LINE_AND_POINT ||
        dsc->id >= BLE_SCANNER_TEMPERATURE_HISTORY_LEN ||
        !dsc->draw_area || dsc->value == LV_CHART_POINT_NONE) {
        return;
    }

    char text[24];
    format_temperature(text, sizeof(text), dsc->value);

    lv_draw_label_dsc_t label_dsc;
    lv_draw_label_dsc_init(&label_dsc);
    label_dsc.color = lv_color_hex(0xF3F7FC);
    label_dsc.font = &lv_font_montserrat_12;
    label_dsc.align = LV_TEXT_ALIGN_CENTER;

    lv_coord_t center_x = (dsc->draw_area->x1 + dsc->draw_area->x2) / 2;
    lv_area_t label_area = {
        .x1 = center_x - 24,
        .y1 = dsc->draw_area->y1 - 15,
        .x2 = center_x + 24,
        .y2 = dsc->draw_area->y1 - 2,
    };
    lv_draw_label(dsc->draw_ctx, &label_dsc, &label_area, text, NULL);

    lv_obj_t *chart = lv_event_get_target(event);
    lv_area_t chart_area;
    lv_obj_get_coords(chart, &chart_area);
    char number[4];
    snprintf(number, sizeof(number), "%u", (unsigned int)dsc->id + 1);
    label_dsc.color = lv_color_hex(0x91A4BC);
    lv_area_t number_area = {
        .x1 = center_x - 8,
        .y1 = chart_area.y2 - 16,
        .x2 = center_x + 8,
        .y2 = chart_area.y2 - 4,
    };
    lv_draw_label(dsc->draw_ctx, &label_dsc, &number_area, number, NULL);
}

static void clear_sensor_chart(void)
{
    lv_chart_set_all_value(s_sensor_chart, s_sensor_chart_series, LV_CHART_POINT_NONE);
    lv_chart_set_range(s_sensor_chart, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    lv_label_set_text(s_sensor_chart_times, "1. --\n2. --\n3. --\n4. --\n5. --");
    lv_chart_refresh(s_sensor_chart);
}

static void update_sensor_page(void)
{
    s_sensor_count = ble_scanner_sensor_snapshot(s_sensors, BLE_SCANNER_MAX_SENSORS);
    uint32_t now_ms = xTaskGetTickCount() * portTICK_PERIOD_MS;
    if (s_sensor_count == 0) {
        s_sensor_index = 0;
        s_sensor_last_switch_ms = now_ms;
        lv_label_set_text(s_sensor_status, "Waiting for DTS BT / BT06 sensors...");
        lv_label_set_text(s_sensor_serial, "Serial: --");
        lv_label_set_text(s_sensor_temperature, "Temperature: --");
        lv_label_set_text(s_sensor_humidity, "Humidity: --");
        lv_label_set_text(s_sensor_battery, "Battery: --");
        lv_label_set_text(s_sensor_distance, "Distance: --");
        lv_label_set_text(s_sensor_details, "No sensor packets received");
        lv_obj_set_style_text_color(s_sensor_temperature, lv_color_hex(0x35D07F), LV_PART_MAIN);
        clear_sensor_chart();
        return;
    }

    if (s_sensor_index >= s_sensor_count) {
        s_sensor_index = 0;
    }
    if (s_sensor_last_switch_ms == 0) {
        s_sensor_last_switch_ms = now_ms;
    } else if ((uint32_t)(now_ms - s_sensor_last_switch_ms) >= SENSOR_AUTO_SWITCH_MS) {
        s_sensor_index = (s_sensor_index + 1) % s_sensor_count;
        s_sensor_last_switch_ms = now_ms;
    }
    size_t index = s_sensor_index;
    const ble_scanner_sensor_t *record = &s_sensors[index];
    const ble_sensor_data_t *sensor = &record->data;
    bool is_bt06 = sensor->type == BLE_SENSOR_BT06;
    char temperature[24];
    char value[160];

    snprintf(value, sizeof(value), is_bt06 ? "BT06 ID: %s" : "Serial: %s", sensor->serial);
    lv_label_set_text(s_sensor_serial, value);

    if (sensor->has_temperature) {
        format_temperature(temperature, sizeof(temperature), sensor->temperature_centi_c);
        snprintf(value, sizeof(value), "Temperature: %s C", temperature);
    } else {
        strcpy(value, sensor->temperature_fault ?
                      "Temperature: sensor error" : "Temperature: not available");
    }
    lv_label_set_text(s_sensor_temperature, value);
    lv_obj_set_style_text_color(s_sensor_temperature,
                                lv_color_hex(sensor->fault || sensor->alarm ? 0xF07178 : 0x35D07F),
                                LV_PART_MAIN);

    if (sensor->has_humidity) {
        snprintf(value, sizeof(value), "Humidity: %u.%02u %%",
                 sensor->humidity_centi_percent / 100,
                 sensor->humidity_centi_percent % 100);
    } else {
        strcpy(value, sensor->humidity_fault ?
                      "Humidity: sensor error" : "Humidity: not available");
    }
    lv_label_set_text(s_sensor_humidity, value);

    if (sensor->has_battery_voltage) {
        snprintf(value, sizeof(value), "Battery: %u.%02u V",
                 sensor->battery_mv / 1000, (sensor->battery_mv % 1000) / 10);
    } else if (sensor->has_battery_percent) {
        snprintf(value, sizeof(value), "Battery: %u %%", sensor->battery_percent);
    } else {
        strcpy(value, "Battery: not available");
    }
    lv_label_set_text(s_sensor_battery, value);

    /* RSSI path-loss estimate: calibrated for -59 dBm at 1 m, indoor factor 2.0. */
    float distance_m = powf(10.0f, (-59.0f - record->filtered_rssi) / 20.0f);
    unsigned int distance_dm = (unsigned int)(distance_m * 10.0f + 0.5f);
    snprintf(value, sizeof(value), "Distance: ~%u.%u m", distance_dm / 10, distance_dm % 10);
    lv_label_set_text(s_sensor_distance, value);

    snprintf(value, sizeof(value), "%s | RSSI: %d dBm\nMAC: %s",
             is_bt06 ? "BT06" : "DTS BT", sensor->rssi, sensor->address);
    lv_label_set_text(s_sensor_details, value);

    uint32_t age_s = (now_ms - sensor->last_seen_ms) / 1000;
    const char *state = sensor->fault ? "status error" : (sensor->alarm ? "alarm" : "OK");
    snprintf(value, sizeof(value), "Sensor %u/%u | %s | updated %lu s ago",
             (unsigned int)(index + 1), (unsigned int)s_sensor_count,
             state, (unsigned long)age_s);
    lv_label_set_text(s_sensor_status, value);

    if (record->temperature_history_count == 0) {
        clear_sensor_chart();
        return;
    }

    lv_chart_set_all_value(s_sensor_chart, s_sensor_chart_series, LV_CHART_POINT_NONE);
    int minimum = record->temperature_history[0];
    int maximum = record->temperature_history[0];
    char history[128] = "";
    for (size_t i = 0; i < record->temperature_history_count; ++i) {
        int sample = record->temperature_history[i];
        if (sample < minimum) minimum = sample;
        if (sample > maximum) maximum = sample;
        lv_chart_set_value_by_id(s_sensor_chart, s_sensor_chart_series, i, sample);

        char item[32];
        int64_t timestamp = record->temperature_history_timestamps[i];
        if (timestamp > 0) {
            time_t sample_time = (time_t)timestamp;
            struct tm local_time;
            localtime_r(&sample_time, &local_time);
            strftime(item, sizeof(item), "%d.%m.%y %H.%M", &local_time);
        } else {
            strcpy(item, "--.--.-- --.--");
        }
        size_t used = strlen(history);
        snprintf(history + used, sizeof(history) - used, "%s%u. %s",
                 i ? "\n" : "", (unsigned int)i + 1, item);
    }

    int center = (minimum + maximum) / 2;
    int half_range = (maximum - minimum) / 2 + 25;
    if (half_range < 50) half_range = 50;
    lv_chart_set_range(s_sensor_chart, LV_CHART_AXIS_PRIMARY_Y,
                       center - half_range, center + half_range);

    lv_label_set_text(s_sensor_chart_times, history[0] ? history : "--");
    lv_chart_refresh(s_sensor_chart);
}

static void sensor_gesture_cb(lv_event_t *event)
{
    LV_UNUSED(event);
    lv_dir_t direction = lv_indev_get_gesture_dir(lv_indev_get_act());
    if (direction != LV_DIR_LEFT && direction != LV_DIR_RIGHT) {
        return;
    }
    if (s_sensor_count < 2) {
        ESP_LOGI(TAG, "Sensor swipe ignored: %u recognized sensor(s)", (unsigned int)s_sensor_count);
        return;
    }

    if (direction == LV_DIR_LEFT) {
        s_sensor_index = (s_sensor_index + 1) % s_sensor_count;
    } else {
        s_sensor_index = (s_sensor_index + s_sensor_count - 1) % s_sensor_count;
    }

    s_sensor_last_switch_ms = xTaskGetTickCount() * portTICK_PERIOD_MS;
    ESP_LOGI(TAG, "Sensor swipe %s: showing %u/%u",
             direction == LV_DIR_LEFT ? "left" : "right",
             (unsigned int)s_sensor_index + 1, (unsigned int)s_sensor_count);
    update_sensor_page();
}

static void sensor_next_cb(lv_event_t *event)
{
    LV_UNUSED(event);
    if (s_sensor_count == 0) {
        return;
    }

    s_sensor_index = (s_sensor_index + 1) % s_sensor_count;
    s_sensor_last_switch_ms = xTaskGetTickCount() * portTICK_PERIOD_MS;
    ESP_LOGI(TAG, "Next sensor button: showing %u/%u",
             (unsigned int)s_sensor_index + 1, (unsigned int)s_sensor_count);
    update_sensor_page();
}

static void scanner_ui_task(void *argument)
{
    LV_UNUSED(argument);

    while (true) {
        uint32_t revision = 0;
        ble_scanner_state_t state = BLE_SCANNER_STATE_UNINITIALIZED;

        if (!s_force_refresh) {
            ble_scanner_device_t probe;
            ble_scanner_snapshot(&probe, 1, &state, &revision);
            if (revision == s_last_revision) {
                if (s_current_page == 2 && lvgl_port_lock(pdMS_TO_TICKS(200))) {
                    update_sensor_page();
                    lvgl_port_unlock();
                }
                vTaskDelay(pdMS_TO_TICKS(500));
                continue;
            }
        }

        if (lvgl_port_lock(pdMS_TO_TICKS(200))) {
            /* Keep the snapshot stable while a touch callback may reference it. */
            s_device_count = ble_scanner_snapshot(s_devices, BLE_SCANNER_MAX_DEVICES,
                                                   &state, &revision);
            s_last_revision = revision;
            s_force_refresh = false;

            char status[80];
            if (state == BLE_SCANNER_STATE_SCANNING) {
                snprintf(status, sizeof(status), "Scanning 1M + Coded | %u devices",
                         (unsigned int)s_device_count);
            } else if (state == BLE_SCANNER_STATE_ERROR) {
                strcpy(status, "BLE error - check USB log");
            } else {
                strcpy(status, "Starting BLE...");
            }
            lv_label_set_text(s_status, status);
            if (s_current_page == 0) {
                rebuild_list();
            } else if (s_current_page == 2) {
                update_sensor_page();
            }
            lvgl_port_unlock();
        }

        vTaskDelay(pdMS_TO_TICKS(750));
    }
}

static void update_wifi_form(void)
{
    if (!s_wifi_connect_attempt) {
        return;
    }

    switch (s_wifi_manager_status.state) {
    case WIFI_MANAGER_STATE_CONNECTING:
        lv_label_set_text(s_wifi_form_status, "Connecting to the network...");
        lv_obj_set_style_text_color(s_wifi_form_status, lv_color_hex(0xF5B942), LV_PART_MAIN);
        lv_obj_add_state(s_wifi_connect, LV_STATE_DISABLED);
        lv_obj_add_flag(s_wifi_keyboard, LV_OBJ_FLAG_HIDDEN);
        break;
    case WIFI_MANAGER_STATE_CONNECTED:
        if (strcmp(s_wifi_manager_status.connected_ssid, s_selected_ssid) == 0) {
            char message[112];
            snprintf(message, sizeof(message), "Connected successfully!\nIP: %s",
                     s_wifi_manager_status.ip);
            lv_label_set_text(s_wifi_form_status, message);
            lv_obj_set_style_text_color(s_wifi_form_status, lv_color_hex(0x35D07F), LV_PART_MAIN);
            lv_obj_clear_state(s_wifi_connect, LV_STATE_DISABLED);
            lv_obj_add_flag(s_wifi_keyboard, LV_OBJ_FLAG_HIDDEN);
        }
        break;
    case WIFI_MANAGER_STATE_DISCONNECTED:
    case WIFI_MANAGER_STATE_ERROR: {
        char message[112];
        if (s_wifi_manager_status.disconnect_reason) {
            snprintf(message, sizeof(message),
                     "Connection failed (reason %d).\nCheck the password and try again.",
                     s_wifi_manager_status.disconnect_reason);
        } else {
            strcpy(message, "Connection failed. Check the password and try again.");
        }
        lv_label_set_text(s_wifi_form_status, message);
        lv_obj_set_style_text_color(s_wifi_form_status, lv_color_hex(0xF07178), LV_PART_MAIN);
        lv_obj_clear_state(s_wifi_connect, LV_STATE_DISABLED);
        if (s_selected_secured) {
            lv_obj_clear_flag(s_wifi_keyboard, LV_OBJ_FLAG_HIDDEN);
        }
        break;
    }
    default:
        break;
    }
}

static void close_wifi_form_cb(lv_event_t *event)
{
    LV_UNUSED(event);
    lv_obj_add_flag(s_wifi_form, LV_OBJ_FLAG_HIDDEN);
}

static void network_clicked_cb(lv_event_t *event)
{
    size_t index = (size_t)(intptr_t)lv_event_get_user_data(event);
    if (index >= s_wifi_network_count) {
        return;
    }

    const wifi_manager_network_t *network = &s_wifi_networks[index];
    strcpy(s_selected_ssid, network->ssid);
    s_selected_secured = network->secured;
    s_wifi_connect_attempt = false;

    lv_label_set_text(s_wifi_form_ssid, network->ssid);
    lv_textarea_set_text(s_wifi_password, "");
    lv_obj_clear_state(s_wifi_connect, LV_STATE_DISABLED);
    lv_label_set_text(s_wifi_form_status,
                      network->secured ? "Enter the network password." :
                                         "Open network. No password is required.");
    lv_obj_set_style_text_color(s_wifi_form_status, lv_color_hex(0x91A4BC), LV_PART_MAIN);

    lv_keyboard_set_textarea(s_wifi_keyboard, s_wifi_password);
    if (network->secured) {
        lv_obj_clear_state(s_wifi_password, LV_STATE_DISABLED);
        lv_obj_clear_flag(s_wifi_keyboard, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_state(s_wifi_password, LV_STATE_DISABLED);
        lv_obj_add_flag(s_wifi_keyboard, LV_OBJ_FLAG_HIDDEN);
    }

    lv_obj_clear_flag(s_wifi_form, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_wifi_form);
}

static void wifi_connect_clicked_cb(lv_event_t *event)
{
    LV_UNUSED(event);
    const char *password = lv_textarea_get_text(s_wifi_password);
    if (s_selected_secured && password[0] == '\0') {
        lv_label_set_text(s_wifi_form_status, "Enter the network password first.");
        lv_obj_set_style_text_color(s_wifi_form_status, lv_color_hex(0xF5B942), LV_PART_MAIN);
        return;
    }

    esp_err_t ret = wifi_manager_connect(s_selected_ssid, password);
    if (ret != ESP_OK) {
        char message[112];
        snprintf(message, sizeof(message), "Cannot start connection: %s", esp_err_to_name(ret));
        lv_label_set_text(s_wifi_form_status, message);
        lv_obj_set_style_text_color(s_wifi_form_status, lv_color_hex(0xF07178), LV_PART_MAIN);
        return;
    }

    s_wifi_connect_attempt = true;
    lv_obj_add_state(s_wifi_connect, LV_STATE_DISABLED);
    lv_obj_add_flag(s_wifi_keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s_wifi_form_status, "Connecting to the network...");
    lv_obj_set_style_text_color(s_wifi_form_status, lv_color_hex(0xF5B942), LV_PART_MAIN);
}

static void wifi_refresh_clicked_cb(lv_event_t *event)
{
    LV_UNUSED(event);
    esp_err_t ret = wifi_manager_start_scan();
    if (ret != ESP_OK && s_wifi_manager_status.state != WIFI_MANAGER_STATE_CONNECTING) {
        ESP_LOGW(TAG, "Cannot start Wi-Fi scan: %s", esp_err_to_name(ret));
    }
}

static void add_wifi_network_button(const wifi_manager_network_t *network, size_t index)
{
    lv_obj_t *button = lv_list_add_btn(s_wifi_list, NULL, "");
    lv_obj_set_width(button, lv_pct(100));
    lv_obj_set_height(button, 58);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x1B2940), LV_PART_MAIN);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x294667), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(button, lv_color_hex(0x31465F), LV_PART_MAIN);
    lv_obj_set_style_radius(button, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_all(button, 7, LV_PART_MAIN);

    lv_obj_t *name = lv_obj_get_child(button, 0);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    lv_label_set_text(name, network->ssid);
    lv_obj_set_width(name, 180);
    lv_obj_set_style_text_font(name, &lv_font_montserrat_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(name, lv_color_hex(0xF3F7FC), LV_PART_MAIN);
    lv_obj_align(name, LV_ALIGN_TOP_LEFT, 0, 0);

    char line[80];
    snprintf(line, sizeof(line), "%d dBm | Ch %u | %s",
             network->rssi, network->channel, network->secured ? "Secured" : "Open");
    lv_obj_t *info = lv_label_create(button);
    lv_label_set_text(info, line);
    lv_obj_set_style_text_font(info, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_style_text_color(info, rssi_color(network->rssi), LV_PART_MAIN);
    lv_obj_align(info, LV_ALIGN_BOTTOM_LEFT, 0, 0);

    lv_obj_add_event_cb(button, network_clicked_cb, LV_EVENT_CLICKED,
                        (void *)(intptr_t)index);
}

static void rebuild_wifi_list(void)
{
    lv_obj_clean(s_wifi_list);

    if (s_wifi_network_count == 0) {
        const char *text = s_wifi_manager_status.state == WIFI_MANAGER_STATE_SCANNING ?
                           "Scanning Wi-Fi networks..." : "No networks found. Tap Refresh.";
        lv_obj_t *empty = lv_list_add_btn(s_wifi_list, NULL, text);
        lv_obj_set_style_bg_color(empty, lv_color_hex(0x111B2D), LV_PART_MAIN);
        lv_obj_set_style_text_color(empty, lv_color_hex(0x91A4BC), LV_PART_MAIN);
        lv_obj_set_style_text_font(empty, &lv_font_montserrat_14, LV_PART_MAIN);
        lv_obj_clear_flag(empty, LV_OBJ_FLAG_CLICKABLE);
        return;
    }

    for (size_t i = 0; i < s_wifi_network_count; ++i) {
        add_wifi_network_button(&s_wifi_networks[i], i);
    }
}

static void update_wifi_page(void)
{
    char status[112];
    lv_color_t color = lv_color_hex(0x91A4BC);
    switch (s_wifi_manager_status.state) {
    case WIFI_MANAGER_STATE_STARTING:
        strcpy(status, "Starting Wi-Fi...");
        color = lv_color_hex(0xF5B942);
        break;
    case WIFI_MANAGER_STATE_SCANNING:
        strcpy(status, "Scanning Wi-Fi networks...");
        color = lv_color_hex(0xF5B942);
        break;
    case WIFI_MANAGER_STATE_SCAN_READY:
        snprintf(status, sizeof(status), "%u networks found. Select a network.",
                 (unsigned int)s_wifi_network_count);
        break;
    case WIFI_MANAGER_STATE_CONNECTING:
        snprintf(status, sizeof(status), "Connecting to %s...",
                 s_wifi_manager_status.connected_ssid);
        color = lv_color_hex(0xF5B942);
        break;
    case WIFI_MANAGER_STATE_CONNECTED:
        snprintf(status, sizeof(status), "Wi-Fi connected: %s\nIP: %s",
                 s_wifi_manager_status.connected_ssid, s_wifi_manager_status.ip);
        color = lv_color_hex(0x35D07F);
        break;
    case WIFI_MANAGER_STATE_DISCONNECTED:
        snprintf(status, sizeof(status), "Wi-Fi connection failed. Reason: %d",
                 s_wifi_manager_status.disconnect_reason);
        color = lv_color_hex(0xF07178);
        break;
    case WIFI_MANAGER_STATE_ERROR:
        strcpy(status, "Wi-Fi error. Check the USB log.");
        color = lv_color_hex(0xF07178);
        break;
    default:
        strcpy(status, "Wi-Fi is not initialized.");
        color = lv_color_hex(0xF07178);
        break;
    }
    lv_label_set_text(s_wifi_status, status);
    lv_obj_set_style_text_color(s_wifi_status, color, LV_PART_MAIN);
}

static void update_mqtt_page(void)
{
    mqtt_publisher_status_t status;
    mqtt_publisher_snapshot(&status);

    char text[96];
    lv_color_t color = lv_color_hex(0x91A4BC);
    switch (status.state) {
    case MQTT_PUBLISHER_DISABLED:
        strcpy(text, "MQTT: password not configured");
        break;
    case MQTT_PUBLISHER_WAITING_WIFI:
        strcpy(text, "MQTT: waiting for Wi-Fi connection");
        color = lv_color_hex(0xF5B942);
        break;
    case MQTT_PUBLISHER_SYNCING_TIME:
        strcpy(text, "MQTT: synchronizing time for TLS");
        color = lv_color_hex(0xF5B942);
        break;
    case MQTT_PUBLISHER_CONNECTING:
        strcpy(text, "MQTT: connecting to broker...");
        color = lv_color_hex(0xF5B942);
        break;
    case MQTT_PUBLISHER_CONNECTED:
        strcpy(text, "MQTT: connected successfully");
        color = lv_color_hex(0x35D07F);
        break;
    case MQTT_PUBLISHER_ERROR:
        if (status.connect_return_code != 0) {
            snprintf(text, sizeof(text), "MQTT: refused (code %d), check Password",
                     status.connect_return_code);
        } else if (status.last_tls_error != 0) {
            snprintf(text, sizeof(text), "MQTT: TLS 0x%X, cert flags 0x%X",
                     status.last_tls_error, status.cert_verify_flags);
        } else {
            snprintf(text, sizeof(text), "MQTT: %s, retrying",
                     esp_err_to_name(status.last_error));
        }
        color = lv_color_hex(0xF07178);
        break;
    default:
        strcpy(text, "MQTT: initializing...");
        break;
    }
    lv_label_set_text(s_mqtt_status, text);
    lv_obj_set_style_text_color(s_mqtt_status, color, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_mqtt_panel, color, LV_PART_MAIN);

    char rssi[16];
    if (status.signal_level != 0) {
        snprintf(rssi, sizeof(rssi), "%d dBm", status.signal_level);
    } else {
        strcpy(rssi, "--");
    }
    char details[256];
    snprintf(details, sizeof(details),
             "Broker: sensors.good-soft.com:8883\n"
             "Topic: %s\n"
             "Interval: %lu min | TLS: on | QoS: 1\n"
             "Ack: %lu | Wi-Fi RSSI: %s",
             status.topic[0] ? status.topic : "not initialized",
             (unsigned long)status.interval_min,
             (unsigned long)status.published_count, rssi);
    lv_label_set_text(s_mqtt_details, details);
}

static void wifi_ui_task(void *argument)
{
    LV_UNUSED(argument);
    uint32_t last_revision = UINT32_MAX;

    while (true) {
        if (lvgl_port_lock(pdMS_TO_TICKS(200))) {
            s_wifi_network_count = wifi_manager_snapshot(s_wifi_networks,
                                                         WIFI_MANAGER_MAX_NETWORKS,
                                                         &s_wifi_manager_status);
            if (s_wifi_manager_status.revision != last_revision) {
                last_revision = s_wifi_manager_status.revision;
                update_wifi_page();
                rebuild_wifi_list();
                update_wifi_form();
            }
            update_mqtt_page();
            lvgl_port_unlock();
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

static void style_page(lv_obj_t *page)
{
    lv_obj_set_size(page, lv_pct(100), 274);
    lv_obj_set_pos(page, 0, 46);
    lv_obj_set_style_bg_color(page, lv_color_hex(0x0B1322), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(page, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(page, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(page, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(page, 0, LV_PART_MAIN);
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE);
}

static lv_obj_t *create_nav_button(int x, const char *text, int page)
{
    lv_obj_t *button = lv_btn_create(s_root);
    lv_obj_set_size(button, 128, 36);
    lv_obj_set_pos(button, x, 5);
    lv_obj_add_event_cb(button, show_page_cb, LV_EVENT_CLICKED, (void *)(intptr_t)page);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_center(label);
    return button;
}

static void create_navigation(void)
{
    s_scanner_tab = create_nav_button(8, "BLE Scanner", 0);
    s_wifi_tab = create_nav_button(168, "Setup", 1);
    s_sensor_tab = create_nav_button(328, "Sensors", 2);
}

static void create_scanner_page(void)
{
    s_scanner_page = lv_obj_create(s_root);
    style_page(s_scanner_page);

    lv_obj_t *title = lv_label_create(s_scanner_page);
    lv_label_set_text(title, "BLE Scanner");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(title, lv_color_hex(0xF3F7FC), LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 12, 4);

    s_status = lv_label_create(s_scanner_page);
    lv_label_set_text(s_status, "Starting BLE...");
    lv_obj_set_style_text_font(s_status, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_status, lv_color_hex(0x91A4BC), LV_PART_MAIN);
    lv_obj_align(s_status, LV_ALIGN_TOP_LEFT, 12, 34);

    lv_obj_t *clear = lv_btn_create(s_scanner_page);
    lv_obj_set_size(clear, 78, 42);
    lv_obj_align(clear, LV_ALIGN_TOP_RIGHT, -8, 2);
    lv_obj_set_style_bg_color(clear, lv_color_hex(0x246BFD), LV_PART_MAIN);
    lv_obj_add_event_cb(clear, clear_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *clear_label = lv_label_create(clear);
    lv_label_set_text(clear_label, "Clear");
    lv_obj_center(clear_label);

    s_device_list = lv_list_create(s_scanner_page);
    lv_obj_set_size(s_device_list, 468, 204);
    lv_obj_align(s_device_list, LV_ALIGN_BOTTOM_MID, 0, -4);
    lv_obj_set_style_bg_color(s_device_list, lv_color_hex(0x111B2D), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_device_list, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_device_list, lv_color_hex(0x263A53), LV_PART_MAIN);
    lv_obj_set_style_radius(s_device_list, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_device_list, 5, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_device_list, 6, LV_PART_MAIN);
}

uint32_t gui_get_data_send_interval_min(void)
{
    return s_data_send_interval_min;
}

static void data_interval_changed_cb(lv_event_t *event)
{
    LV_UNUSED(event);
    s_data_send_interval_min = (uint32_t)lv_spinbox_get_value(s_data_interval);
    mqtt_publisher_set_interval_min(s_data_send_interval_min);
}

static void data_interval_step_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code != LV_EVENT_SHORT_CLICKED && code != LV_EVENT_LONG_PRESSED_REPEAT) {
        return;
    }

    if ((bool)(intptr_t)lv_event_get_user_data(event)) {
        lv_spinbox_increment(s_data_interval);
    } else {
        lv_spinbox_decrement(s_data_interval);
    }
    s_data_send_interval_min = (uint32_t)lv_spinbox_get_value(s_data_interval);
    mqtt_publisher_set_interval_min(s_data_send_interval_min);
}

static void mqtt_password_focused_cb(lv_event_t *event)
{
    LV_UNUSED(event);
    lv_keyboard_set_textarea(s_mqtt_keyboard, s_mqtt_password);
    lv_obj_clear_flag(s_mqtt_keyboard, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_mqtt_keyboard);
}

static void mqtt_keyboard_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
        lv_obj_add_flag(s_mqtt_keyboard, LV_OBJ_FLAG_HIDDEN);
    }
}

static void mqtt_apply_clicked_cb(lv_event_t *event)
{
    LV_UNUSED(event);
    const char *password = lv_textarea_get_text(s_mqtt_password);
    if (password[0] == '\0') {
        lv_label_set_text(s_mqtt_status, "MQTT: enter the device password first.");
        lv_obj_set_style_text_color(s_mqtt_status, lv_color_hex(0xF07178), LV_PART_MAIN);
        return;
    }

    esp_err_t ret = mqtt_publisher_set_password(password);
    if (ret == ESP_OK) {
        lv_label_set_text(s_mqtt_status, "MQTT: password applied, connecting...");
        lv_obj_set_style_text_color(s_mqtt_status, lv_color_hex(0xF5B942), LV_PART_MAIN);
        lv_obj_add_flag(s_mqtt_keyboard, LV_OBJ_FLAG_HIDDEN);
    } else {
        char message[96];
        snprintf(message, sizeof(message), "MQTT password rejected: %s", esp_err_to_name(ret));
        lv_label_set_text(s_mqtt_status, message);
        lv_obj_set_style_text_color(s_mqtt_status, lv_color_hex(0xF07178), LV_PART_MAIN);
    }
}

static void create_wifi_page(void)
{
    s_wifi_page = lv_obj_create(s_root);
    style_page(s_wifi_page);

    lv_obj_t *title = lv_label_create(s_wifi_page);
    lv_label_set_text(title, "Setup");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(title, lv_color_hex(0xF3F7FC), LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 12, 4);

    s_wifi_status = lv_label_create(s_wifi_page);
    lv_label_set_text(s_wifi_status, "Starting Wi-Fi...");
    lv_label_set_long_mode(s_wifi_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_wifi_status, 340);
    lv_obj_set_style_text_font(s_wifi_status, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_wifi_status, lv_color_hex(0x91A4BC), LV_PART_MAIN);
    lv_obj_align(s_wifi_status, LV_ALIGN_TOP_LEFT, 12, 36);

    lv_obj_t *refresh = lv_btn_create(s_wifi_page);
    lv_obj_set_size(refresh, 88, 38);
    lv_obj_align(refresh, LV_ALIGN_TOP_RIGHT, -8, 0);
    lv_obj_set_style_bg_color(refresh, lv_color_hex(0x246BFD), LV_PART_MAIN);
    lv_obj_add_event_cb(refresh, wifi_refresh_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *refresh_label = lv_label_create(refresh);
    lv_label_set_text(refresh_label, "Refresh");
    lv_obj_center(refresh_label);

    uint8_t mac[6];
    char mac_text[48];
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK) {
        snprintf(mac_text, sizeof(mac_text), "Device MAC: %02X:%02X:%02X:%02X:%02X:%02X",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    } else {
        strcpy(mac_text, "Device MAC: unavailable");
    }
    lv_obj_t *mac_label = lv_label_create(s_wifi_page);
    lv_label_set_text(mac_label, mac_text);
    lv_obj_set_style_text_font(mac_label, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_style_text_color(mac_label, lv_color_hex(0x62A8FF), LV_PART_MAIN);
    lv_obj_align(mac_label, LV_ALIGN_TOP_LEFT, 12, 70);

    lv_obj_t *interval_caption = lv_label_create(s_wifi_page);
    lv_label_set_text(interval_caption, "Data send interval (min)");
    lv_obj_set_style_text_font(interval_caption, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_align(interval_caption, LV_ALIGN_TOP_LEFT, 12, 94);

    lv_obj_t *minus = lv_btn_create(s_wifi_page);
    lv_obj_set_size(minus, 38, 38);
    lv_obj_align(minus, LV_ALIGN_TOP_LEFT, 12, 112);
    lv_obj_add_event_cb(minus, data_interval_step_cb, LV_EVENT_ALL, (void *)(intptr_t)false);
    lv_obj_t *minus_label = lv_label_create(minus);
    lv_label_set_text(minus_label, "-");
    lv_obj_center(minus_label);

    s_data_interval = lv_spinbox_create(s_wifi_page);
    lv_obj_set_size(s_data_interval, 100, 38);
    lv_obj_align(s_data_interval, LV_ALIGN_TOP_LEFT, 55, 112);
    lv_spinbox_set_range(s_data_interval, 1, 1440);
    lv_spinbox_set_digit_format(s_data_interval, 4, 0);
    lv_spinbox_set_step(s_data_interval, 1);
    lv_spinbox_set_value(s_data_interval, 1);
    lv_obj_add_event_cb(s_data_interval, data_interval_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t *plus = lv_btn_create(s_wifi_page);
    lv_obj_set_size(plus, 38, 38);
    lv_obj_align(plus, LV_ALIGN_TOP_LEFT, 160, 112);
    lv_obj_add_event_cb(plus, data_interval_step_cb, LV_EVENT_ALL, (void *)(intptr_t)true);
    lv_obj_t *plus_label = lv_label_create(plus);
    lv_label_set_text(plus_label, "+");
    lv_obj_center(plus_label);

    lv_obj_t *mqtt_password_caption = lv_label_create(s_wifi_page);
    lv_label_set_text(mqtt_password_caption, "Password");
    lv_obj_set_style_text_font(mqtt_password_caption, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_align(mqtt_password_caption, LV_ALIGN_TOP_LEFT, 250, 70);

    s_mqtt_password = lv_textarea_create(s_wifi_page);
    lv_obj_set_size(s_mqtt_password, 136, 40);
    lv_obj_align(s_mqtt_password, LV_ALIGN_TOP_LEFT, 250, 88);
    lv_textarea_set_one_line(s_mqtt_password, true);
    lv_textarea_set_password_mode(s_mqtt_password, true);
    lv_textarea_set_password_show_time(s_mqtt_password, 1000);
    lv_textarea_set_max_length(s_mqtt_password, MQTT_PUBLISHER_PASSWORD_LEN);
    lv_textarea_set_placeholder_text(s_mqtt_password, "Device password");
    lv_obj_add_event_cb(s_mqtt_password, mqtt_password_focused_cb, LV_EVENT_FOCUSED, NULL);

    lv_obj_t *mqtt_apply = lv_btn_create(s_wifi_page);
    lv_obj_set_size(mqtt_apply, 80, 40);
    lv_obj_align(mqtt_apply, LV_ALIGN_TOP_RIGHT, -8, 88);
    lv_obj_set_style_bg_color(mqtt_apply, lv_color_hex(0x246BFD), LV_PART_MAIN);
    lv_obj_add_event_cb(mqtt_apply, mqtt_apply_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *mqtt_apply_label = lv_label_create(mqtt_apply);
    lv_label_set_text(mqtt_apply_label, "Apply");
    lv_obj_center(mqtt_apply_label);

    s_mqtt_panel = lv_obj_create(s_wifi_page);
    lv_obj_set_size(s_mqtt_panel, 224, 132);
    lv_obj_align(s_mqtt_panel, LV_ALIGN_TOP_LEFT, 244, 134);
    lv_obj_set_style_bg_color(s_mqtt_panel, lv_color_hex(0x111B2D), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_mqtt_panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_mqtt_panel, lv_color_hex(0x91A4BC), LV_PART_MAIN);
    lv_obj_set_style_radius(s_mqtt_panel, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_mqtt_panel, 0, LV_PART_MAIN);
    lv_obj_clear_flag(s_mqtt_panel, LV_OBJ_FLAG_SCROLLABLE);

    s_mqtt_status = lv_label_create(s_mqtt_panel);
    lv_label_set_text(s_mqtt_status, "MQTT: password not configured");
    lv_label_set_long_mode(s_mqtt_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_mqtt_status, 206);
    lv_obj_set_style_text_font(s_mqtt_status, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_mqtt_status, lv_color_hex(0x91A4BC), LV_PART_MAIN);
    lv_obj_align(s_mqtt_status, LV_ALIGN_TOP_LEFT, 6, 4);

    s_mqtt_details = lv_label_create(s_mqtt_panel);
    lv_label_set_text(s_mqtt_details, "Broker: sensors.good-soft.com:8883\n"
                                      "Topic: not initialized\n"
                                      "Interval: 1 min | TLS: on | QoS: 1\n"
                                      "Ack: 0 | Wi-Fi RSSI: --");
    lv_label_set_long_mode(s_mqtt_details, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_mqtt_details, 206);
    lv_obj_set_style_text_font(s_mqtt_details, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_mqtt_details, lv_color_hex(0xD7E1EE), LV_PART_MAIN);
    lv_obj_set_style_text_line_space(s_mqtt_details, 1, LV_PART_MAIN);
    lv_obj_align(s_mqtt_details, LV_ALIGN_TOP_LEFT, 6, 42);

    s_mqtt_keyboard = lv_keyboard_create(s_wifi_page);
    lv_obj_set_size(s_mqtt_keyboard, 468, 150);
    lv_obj_align(s_mqtt_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(s_mqtt_keyboard, s_mqtt_password);
    lv_obj_add_event_cb(s_mqtt_keyboard, mqtt_keyboard_event_cb, LV_EVENT_ALL, NULL);
    lv_obj_add_flag(s_mqtt_keyboard, LV_OBJ_FLAG_HIDDEN);

    s_wifi_list = lv_list_create(s_wifi_page);
    lv_obj_set_size(s_wifi_list, 218, 110);
    lv_obj_align(s_wifi_list, LV_ALIGN_TOP_LEFT, 12, 156);
    lv_obj_set_style_bg_color(s_wifi_list, lv_color_hex(0x111B2D), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_wifi_list, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_wifi_list, lv_color_hex(0x263A53), LV_PART_MAIN);
    lv_obj_set_style_radius(s_wifi_list, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_wifi_list, 5, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_wifi_list, 6, LV_PART_MAIN);
}

static void create_wifi_form(void)
{
    s_wifi_form = lv_obj_create(s_root);
    lv_obj_set_size(s_wifi_form, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s_wifi_form, lv_color_hex(0x0B1322), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_wifi_form, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_wifi_form, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_wifi_form, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_wifi_form, 12, LV_PART_MAIN);
    lv_obj_clear_flag(s_wifi_form, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *back = lv_btn_create(s_wifi_form);
    lv_obj_set_size(back, 76, 38);
    lv_obj_align(back, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x246BFD), LV_PART_MAIN);
    lv_obj_add_event_cb(back, close_wifi_form_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_label = lv_label_create(back);
    lv_label_set_text(back_label, "< Back");
    lv_obj_center(back_label);

    lv_obj_t *title = lv_label_create(s_wifi_form);
    lv_label_set_text(title, "Connect to Wi-Fi");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_18, LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_RIGHT, 0, 10);

    s_wifi_form_ssid = lv_label_create(s_wifi_form);
    lv_label_set_long_mode(s_wifi_form_ssid, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_wifi_form_ssid, 200);
    lv_obj_set_style_text_font(s_wifi_form_ssid, &lv_font_montserrat_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_wifi_form_ssid, lv_color_hex(0x62A8FF), LV_PART_MAIN);
    lv_obj_align(s_wifi_form_ssid, LV_ALIGN_TOP_LEFT, 0, 60);

    s_wifi_form_status = lv_label_create(s_wifi_form);
    lv_label_set_long_mode(s_wifi_form_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_wifi_form_status, 456);
    lv_obj_set_style_text_font(s_wifi_form_status, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_wifi_form_status, lv_color_hex(0x91A4BC), LV_PART_MAIN);
    lv_obj_align(s_wifi_form_status, LV_ALIGN_TOP_LEFT, 0, 110);

    lv_obj_t *password_caption = lv_label_create(s_wifi_form);
    lv_label_set_text(password_caption, "Password");
    lv_obj_set_style_text_font(password_caption, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_align(password_caption, LV_ALIGN_TOP_LEFT, 220, 40);

    s_wifi_password = lv_textarea_create(s_wifi_form);
    lv_obj_set_size(s_wifi_password, 136, 42);
    lv_obj_align(s_wifi_password, LV_ALIGN_TOP_LEFT, 220, 56);
    lv_textarea_set_one_line(s_wifi_password, true);
    lv_textarea_set_password_mode(s_wifi_password, true);
    lv_textarea_set_max_length(s_wifi_password, 63);
    lv_textarea_set_placeholder_text(s_wifi_password, "Network password");

    s_wifi_connect = lv_btn_create(s_wifi_form);
    lv_obj_set_size(s_wifi_connect, 88, 40);
    lv_obj_align(s_wifi_connect, LV_ALIGN_TOP_RIGHT, 0, 58);
    lv_obj_set_style_bg_color(s_wifi_connect, lv_color_hex(0x246BFD), LV_PART_MAIN);
    lv_obj_add_event_cb(s_wifi_connect, wifi_connect_clicked_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *connect_label = lv_label_create(s_wifi_connect);
    lv_label_set_text(connect_label, "Connect");
    lv_obj_center(connect_label);

    s_wifi_keyboard = lv_keyboard_create(s_wifi_form);
    lv_obj_set_size(s_wifi_keyboard, 456, 150);
    lv_obj_align(s_wifi_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(s_wifi_keyboard, s_wifi_password);

    lv_obj_add_flag(s_wifi_form, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t *create_sensor_panel(lv_obj_t *parent, int x, int width)
{
    lv_obj_t *panel = lv_obj_create(parent);
    lv_obj_set_size(panel, width, 232);
    lv_obj_set_pos(panel, x, 36);
    lv_obj_set_style_bg_color(panel, lv_color_hex(0x111B2D), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(panel, lv_color_hex(0x263A53), LV_PART_MAIN);
    lv_obj_set_style_radius(panel, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_all(panel, 0, LV_PART_MAIN);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_GESTURE_BUBBLE);
    return panel;
}

static void create_sensor_page(void)
{
    s_sensor_page = lv_obj_create(s_root);
    style_page(s_sensor_page);
    lv_obj_add_flag(s_sensor_page, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_sensor_page, sensor_gesture_cb, LV_EVENT_GESTURE, NULL);

    lv_obj_t *title = lv_label_create(s_sensor_page);
    lv_label_set_text(title, "Sensors");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(title, lv_color_hex(0xF3F7FC), LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 12, 4);

    lv_obj_t *next_sensor = lv_btn_create(s_sensor_page);
    lv_obj_set_size(next_sensor, 34, 28);
    lv_obj_align(next_sensor, LV_ALIGN_TOP_LEFT, 102, 2);
    lv_obj_set_style_bg_color(next_sensor, lv_color_hex(0x246BFD), LV_PART_MAIN);
    lv_obj_set_style_bg_color(next_sensor, lv_color_hex(0x1B2940), LV_PART_MAIN | LV_STATE_PRESSED);
    lv_obj_set_style_radius(next_sensor, 6, LV_PART_MAIN);
    lv_obj_set_style_border_width(next_sensor, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(next_sensor, sensor_next_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *next_label = lv_label_create(next_sensor);
    lv_label_set_text(next_label, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_font(next_label, &lv_font_montserrat_16, LV_PART_MAIN);
    lv_obj_center(next_label);

    s_sensor_status = lv_label_create(s_sensor_page);
    lv_label_set_long_mode(s_sensor_status, LV_LABEL_LONG_DOT);
    lv_obj_set_width(s_sensor_status, 350);
    lv_obj_set_style_text_font(s_sensor_status, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_sensor_status, lv_color_hex(0x91A4BC), LV_PART_MAIN);
    lv_obj_set_style_text_align(s_sensor_status, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_align(s_sensor_status, LV_ALIGN_TOP_RIGHT, -12, 9);

    lv_obj_t *left = create_sensor_panel(s_sensor_page, 6, 224);
    lv_obj_t *right = create_sensor_panel(s_sensor_page, 238, 230);

    s_sensor_serial = lv_label_create(left);
    lv_label_set_text(s_sensor_serial, "Serial: --");
    lv_obj_set_style_text_font(s_sensor_serial, &lv_font_montserrat_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_sensor_serial, lv_color_hex(0x62A8FF), LV_PART_MAIN);
    lv_obj_align(s_sensor_serial, LV_ALIGN_TOP_LEFT, 12, 10);

    s_sensor_temperature = lv_label_create(left);
    lv_label_set_text(s_sensor_temperature, "Temperature: --");
    lv_obj_set_style_text_font(s_sensor_temperature, &lv_font_montserrat_18, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_sensor_temperature, lv_color_hex(0x35D07F), LV_PART_MAIN);
    lv_obj_align(s_sensor_temperature, LV_ALIGN_TOP_LEFT, 12, 44);

    s_sensor_humidity = lv_label_create(left);
    lv_label_set_text(s_sensor_humidity, "Humidity: --");
    lv_obj_set_style_text_font(s_sensor_humidity, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_sensor_humidity, lv_color_hex(0xD7E1EE), LV_PART_MAIN);
    lv_obj_align(s_sensor_humidity, LV_ALIGN_TOP_LEFT, 12, 82);

    s_sensor_battery = lv_label_create(left);
    lv_label_set_text(s_sensor_battery, "Battery: --");
    lv_obj_set_style_text_font(s_sensor_battery, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_sensor_battery, lv_color_hex(0xD7E1EE), LV_PART_MAIN);
    lv_obj_align(s_sensor_battery, LV_ALIGN_TOP_LEFT, 12, 114);

    s_sensor_distance = lv_label_create(left);
    lv_label_set_text(s_sensor_distance, "Distance: --");
    lv_obj_set_style_text_font(s_sensor_distance, &lv_font_montserrat_16, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_sensor_distance, lv_color_hex(0xF5B942), LV_PART_MAIN);
    lv_obj_align(s_sensor_distance, LV_ALIGN_TOP_LEFT, 12, 146);

    s_sensor_details = lv_label_create(left);
    lv_label_set_long_mode(s_sensor_details, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_sensor_details, 200);
    lv_obj_set_style_text_font(s_sensor_details, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_sensor_details, lv_color_hex(0x91A4BC), LV_PART_MAIN);
    lv_obj_set_style_text_line_space(s_sensor_details, 2, LV_PART_MAIN);
    lv_obj_align(s_sensor_details, LV_ALIGN_TOP_LEFT, 12, 184);

    lv_obj_t *chart_title = lv_label_create(right);
    lv_label_set_text(chart_title, "Temperature history (last 5)");
    lv_obj_set_style_text_font(chart_title, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(chart_title, lv_color_hex(0xF3F7FC), LV_PART_MAIN);
    lv_obj_align(chart_title, LV_ALIGN_TOP_LEFT, 10, 7);

    s_sensor_chart = lv_chart_create(right);
    lv_obj_add_flag(s_sensor_chart, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_set_size(s_sensor_chart, 206, 108);
    lv_obj_align(s_sensor_chart, LV_ALIGN_TOP_LEFT, 12, 28);
    lv_obj_set_style_bg_color(s_sensor_chart, lv_color_hex(0x0B1322), LV_PART_MAIN);
    lv_obj_set_style_border_color(s_sensor_chart, lv_color_hex(0x31465F), LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_sensor_chart, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_top(s_sensor_chart, 17, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(s_sensor_chart, 18, LV_PART_MAIN);
    lv_obj_set_style_pad_left(s_sensor_chart, 22, LV_PART_MAIN);
    lv_obj_set_style_pad_right(s_sensor_chart, 22, LV_PART_MAIN);
    lv_obj_set_style_line_color(s_sensor_chart, lv_color_hex(0x263A53), LV_PART_MAIN);
    lv_obj_set_style_line_width(s_sensor_chart, 2, LV_PART_ITEMS);
    lv_obj_set_style_size(s_sensor_chart, 5, LV_PART_INDICATOR);
    lv_chart_set_type(s_sensor_chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(s_sensor_chart, BLE_SCANNER_TEMPERATURE_HISTORY_LEN);
    lv_chart_set_div_line_count(s_sensor_chart, 3, 5);
    lv_chart_set_range(s_sensor_chart, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    s_sensor_chart_series = lv_chart_add_series(s_sensor_chart, lv_color_hex(0x62A8FF),
                                                 LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_all_value(s_sensor_chart, s_sensor_chart_series, LV_CHART_POINT_NONE);
    lv_obj_add_event_cb(s_sensor_chart, sensor_chart_draw_cb, LV_EVENT_DRAW_PART_END, NULL);

    s_sensor_chart_times = lv_label_create(right);
    lv_label_set_text(s_sensor_chart_times, "--");
    lv_label_set_long_mode(s_sensor_chart_times, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_sensor_chart_times, 206);
    lv_obj_set_style_text_font(s_sensor_chart_times, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_sensor_chart_times, lv_color_hex(0xD7E1EE), LV_PART_MAIN);
    lv_obj_set_style_text_line_space(s_sensor_chart_times, 1, LV_PART_MAIN);
    lv_obj_align(s_sensor_chart_times, LV_ALIGN_TOP_LEFT, 12, 142);

    lv_obj_add_flag(s_sensor_page, LV_OBJ_FLAG_HIDDEN);
}

static void create_details_panel(void)
{
    s_details = lv_obj_create(s_root);
    lv_obj_set_size(s_details, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s_details, lv_color_hex(0x0B1322), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_details, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_details, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_details, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_details, 12, LV_PART_MAIN);

    lv_obj_t *back = lv_btn_create(s_details);
    lv_obj_set_size(back, 76, 38);
    lv_obj_align(back, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x246BFD), LV_PART_MAIN);
    lv_obj_add_event_cb(back, close_details_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_label = lv_label_create(back);
    lv_label_set_text(back_label, "< Back");
    lv_obj_center(back_label);

    lv_obj_t *title = lv_label_create(s_details);
    lv_label_set_text(title, "Device details");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_18, LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_RIGHT, 0, 10);

    s_details_name = lv_label_create(s_details);
    lv_label_set_long_mode(s_details_name, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_details_name, 456);
    lv_obj_set_style_text_font(s_details_name, &lv_font_montserrat_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_details_name, lv_color_hex(0x62A8FF), LV_PART_MAIN);
    lv_obj_align(s_details_name, LV_ALIGN_TOP_LEFT, 0, 58);

    s_details_text = lv_label_create(s_details);
    lv_label_set_long_mode(s_details_text, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_details_text, 456);
    lv_obj_set_style_text_font(s_details_text, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_details_text, lv_color_hex(0xD7E1EE), LV_PART_MAIN);
    lv_obj_set_style_text_line_space(s_details_text, 2, LV_PART_MAIN);
    lv_obj_align(s_details_text, LV_ALIGN_TOP_LEFT, 0, 90);

    lv_obj_add_flag(s_details, LV_OBJ_FLAG_HIDDEN);
}

void gui_init(void)
{
    /* Display sensor reception timestamps in Moscow time (UTC+3). */
    setenv("TZ", "MSK-3", 1);
    tzset();

    if (!lvgl_port_lock(portMAX_DELAY)) {
        ESP_LOGE(TAG, "Cannot lock LVGL");
        return;
    }

    s_root = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_root, lv_pct(100), lv_pct(100));
    lv_obj_set_style_bg_color(s_root, lv_color_hex(0x0B1322), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_root, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_root, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_root, 0, LV_PART_MAIN);
    lv_obj_clear_flag(s_root, LV_OBJ_FLAG_SCROLLABLE);

    create_navigation();
    create_scanner_page();
    create_wifi_page();
    create_sensor_page();
    create_details_panel();
    create_wifi_form();
    show_page(false);
    rebuild_list();
    rebuild_wifi_list();
    update_sensor_page();
    lvgl_port_unlock();

    BaseType_t created = xTaskCreate(scanner_ui_task, "ble_ui", 8192, NULL, 4, NULL);
    if (created != pdPASS) {
        ESP_LOGE(TAG, "Cannot create BLE UI task");
    }
    created = xTaskCreate(wifi_ui_task, "wifi_ui", 8192, NULL, 4, NULL);
    if (created != pdPASS) {
        ESP_LOGE(TAG, "Cannot create Wi-Fi UI task");
    }
}
