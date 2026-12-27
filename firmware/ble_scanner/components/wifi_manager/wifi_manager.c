#include "wifi_manager.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "WIFI_MANAGER";

static SemaphoreHandle_t s_lock;
static wifi_manager_network_t s_networks[WIFI_MANAGER_MAX_NETWORKS];
static size_t s_network_count;
static wifi_manager_status_t s_status = {
    .state = WIFI_MANAGER_STATE_UNINITIALIZED,
    .disconnect_reason = 0,
};
static wifi_ap_record_t s_scan_results[WIFI_MANAGER_MAX_NETWORKS];

static void set_state(wifi_manager_state_t state)
{
    s_status.state = state;
    s_status.revision++;
}

static void copy_ssid(char *destination, const uint8_t *source)
{
    memcpy(destination, source, 32);
    destination[32] = '\0';
}

static void add_scanned_network(const wifi_ap_record_t *record)
{
    if (record->ssid[0] == '\0') {
        return;
    }

    char ssid[WIFI_MANAGER_SSID_LEN];
    copy_ssid(ssid, record->ssid);

    size_t index = s_network_count;
    for (size_t i = 0; i < s_network_count; ++i) {
        if (strcmp(s_networks[i].ssid, ssid) == 0) {
            index = i;
            if (record->rssi <= s_networks[i].rssi) {
                return;
            }
            break;
        }
    }

    if (index == WIFI_MANAGER_MAX_NETWORKS) {
        return;
    }
    if (index == s_network_count) {
        s_network_count++;
    }

    wifi_manager_network_t *network = &s_networks[index];
    memset(network, 0, sizeof(*network));
    strcpy(network->ssid, ssid);
    network->rssi = record->rssi;
    network->channel = record->primary;
    network->secured = record->authmode != WIFI_AUTH_OPEN;
}

static void wifi_event_handler(void *argument, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    (void)argument;

    if (base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        ESP_LOGI(TAG, "Wi-Fi station started");
        esp_err_t ret = wifi_manager_start_scan();
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "Initial Wi-Fi scan failed: %s", esp_err_to_name(ret));
        }
        return;
    }

    if (base == WIFI_EVENT && event_id == WIFI_EVENT_SCAN_DONE) {
        uint16_t count = WIFI_MANAGER_MAX_NETWORKS;
        memset(s_scan_results, 0, sizeof(s_scan_results));
        esp_err_t ret = esp_wifi_scan_get_ap_records(&count, s_scan_results);

        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            if (s_status.state == WIFI_MANAGER_STATE_SCANNING) {
                s_network_count = 0;
                if (ret == ESP_OK) {
                    for (uint16_t i = 0; i < count; ++i) {
                        add_scanned_network(&s_scan_results[i]);
                    }
                    set_state(s_status.connected ? WIFI_MANAGER_STATE_CONNECTED
                                                 : WIFI_MANAGER_STATE_SCAN_READY);
                    ESP_LOGI(TAG, "Wi-Fi scan complete: %u unique networks",
                             (unsigned int)s_network_count);
                } else {
                    set_state(WIFI_MANAGER_STATE_ERROR);
                    ESP_LOGE(TAG, "Cannot read Wi-Fi scan results: %s", esp_err_to_name(ret));
                }
            }
            xSemaphoreGive(s_lock);
        }
        return;
    }

    if (base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *event = event_data;
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            s_status.connected = false;
            s_status.ip[0] = '\0';
            s_status.disconnect_reason = event ? event->reason : 0;
            set_state(WIFI_MANAGER_STATE_DISCONNECTED);
            xSemaphoreGive(s_lock);
        }
        ESP_LOGW(TAG, "Wi-Fi disconnected, reason %d", event ? event->reason : 0);
        return;
    }

    if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = event_data;
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            s_status.connected = true;
            s_status.disconnect_reason = 0;
            if (event) {
                snprintf(s_status.ip, sizeof(s_status.ip), IPSTR, IP2STR(&event->ip_info.ip));
            }
            set_state(WIFI_MANAGER_STATE_CONNECTED);
            xSemaphoreGive(s_lock);
        }
        ESP_LOGI(TAG, "Wi-Fi connected, IP %s", s_status.ip);
    }
}

esp_err_t wifi_manager_init(void)
{
    if (s_status.state != WIFI_MANAGER_STATE_UNINITIALIZED) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_lock) {
        s_lock = xSemaphoreCreateMutex();
        if (!s_lock) {
            return ESP_ERR_NO_MEM;
        }
    }

    esp_err_t ret = esp_netif_init();
    if (ret != ESP_OK) {
        goto fail;
    }
    ret = esp_event_loop_create_default();
    if (ret != ESP_OK) {
        goto fail;
    }
    if (!esp_netif_create_default_wifi_sta()) {
        ret = ESP_FAIL;
        goto fail;
    }

    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    ret = esp_wifi_init(&config);
    if (ret != ESP_OK) {
        goto fail;
    }
    ret = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                              wifi_event_handler, NULL, NULL);
    if (ret != ESP_OK) {
        goto fail;
    }
    ret = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                              wifi_event_handler, NULL, NULL);
    if (ret != ESP_OK) {
        goto fail;
    }
    ret = esp_wifi_set_mode(WIFI_MODE_STA);
    if (ret != ESP_OK) {
        goto fail;
    }

    set_state(WIFI_MANAGER_STATE_STARTING);
    ret = esp_wifi_start();
    if (ret != ESP_OK) {
        goto fail;
    }

    wifi_config_t saved_config = {0};
    ret = esp_wifi_get_config(WIFI_IF_STA, &saved_config);
    if (ret == ESP_OK && saved_config.sta.ssid[0] != '\0') {
        ESP_LOGI(TAG, "Restoring saved Wi-Fi connection, SSID %s",
                 (const char *)saved_config.sta.ssid);
        return wifi_manager_connect((const char *)saved_config.sta.ssid,
                                    (const char *)saved_config.sta.password);
    }
    return ESP_OK;

fail:
    set_state(WIFI_MANAGER_STATE_ERROR);
    ESP_LOGE(TAG, "Wi-Fi initialization failed: %s", esp_err_to_name(ret));
    return ret;
}

esp_err_t wifi_manager_start_scan(void)
{
    if (!s_lock) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (s_status.state == WIFI_MANAGER_STATE_CONNECTING) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    if (s_status.state == WIFI_MANAGER_STATE_SCANNING) {
        xSemaphoreGive(s_lock);
        return ESP_OK;
    }

    wifi_manager_state_t previous_state = s_status.state;
    set_state(WIFI_MANAGER_STATE_SCANNING);
    xSemaphoreGive(s_lock);

    esp_err_t ret = esp_wifi_scan_start(NULL, false);
    if (ret != ESP_OK) {
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            set_state(previous_state);
            xSemaphoreGive(s_lock);
        }
    }
    return ret;
}

esp_err_t wifi_manager_connect(const char *ssid, const char *password)
{
    if (!s_lock || !ssid || !password || ssid[0] == '\0' ||
        strlen(ssid) > 32 || strlen(password) >= 64) {
        return ESP_ERR_INVALID_ARG;
    }

    wifi_config_t config = {0};
    memcpy(config.sta.ssid, ssid, strlen(ssid));
    memcpy(config.sta.password, password, strlen(password));
    config.sta.threshold.authmode = WIFI_AUTH_OPEN;
    config.sta.pmf_cfg.capable = true;
    config.sta.pmf_cfg.required = false;

    esp_wifi_scan_stop();
    esp_wifi_disconnect();

    esp_err_t ret = esp_wifi_set_config(WIFI_IF_STA, &config);
    if (ret != ESP_OK) {
        return ret;
    }

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    s_status.connected = false;
    s_status.ip[0] = '\0';
    s_status.disconnect_reason = 0;
    memset(s_status.connected_ssid, 0, sizeof(s_status.connected_ssid));
    strcpy(s_status.connected_ssid, ssid);
    set_state(WIFI_MANAGER_STATE_CONNECTING);
    xSemaphoreGive(s_lock);

    ret = esp_wifi_connect();
    if (ret != ESP_OK) {
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            set_state(WIFI_MANAGER_STATE_DISCONNECTED);
            xSemaphoreGive(s_lock);
        }
        ESP_LOGW(TAG, "Wi-Fi connect request failed: %s", esp_err_to_name(ret));
    } else {
        ESP_LOGI(TAG, "Connecting to Wi-Fi SSID %s", ssid);
    }
    return ret;
}

static int compare_networks(const void *lhs, const void *rhs)
{
    const wifi_manager_network_t *a = lhs;
    const wifi_manager_network_t *b = rhs;
    if (a->rssi != b->rssi) {
        return (int)b->rssi - (int)a->rssi;
    }
    return strcmp(a->ssid, b->ssid);
}

size_t wifi_manager_snapshot(wifi_manager_network_t *out, size_t max_networks,
                             wifi_manager_status_t *status)
{
    if (!s_lock) {
        if (status) {
            memset(status, 0, sizeof(*status));
        }
        return 0;
    }

    size_t count = 0;
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        if (out && max_networks > 0) {
            count = s_network_count < max_networks ? s_network_count : max_networks;
            memcpy(out, s_networks, count * sizeof(out[0]));
        }
        if (status) {
            *status = s_status;
        }
        xSemaphoreGive(s_lock);
    }

    if (out && count > 0) {
        qsort(out, count, sizeof(out[0]), compare_networks);
    }
    return count;
}
