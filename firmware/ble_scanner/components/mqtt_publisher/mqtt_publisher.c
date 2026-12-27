#include "mqtt_publisher.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mqtt_client.h"
#include "wifi_manager.h"

#define MQTT_BROKER_HOST       "sensors.good-soft.com"
#define MQTT_BROKER_PORT       8883
#define MQTT_SNTP_SERVER       "pool.ntp.org"
#define MQTT_DEFAULT_INTERVAL  1U

static const char *TAG = "MQTT_PUBLISHER";

extern const uint8_t ca_crt_start[] asm("_binary_ca_crt_start");

static SemaphoreHandle_t s_lock;
static esp_mqtt_client_handle_t s_client;
static char s_password[MQTT_PUBLISHER_PASSWORD_LEN + 1];
static bool s_password_set;
static uint32_t s_config_revision;
static uint32_t s_interval_min = MQTT_DEFAULT_INTERVAL;
static bool s_force_publish;
static bool s_sntp_initialized;
static bool s_time_synced;

static char s_username[18];
static char s_client_id[40];
static char s_topic[64];
static mqtt_publisher_status_t s_status = {
    .state = MQTT_PUBLISHER_DISABLED,
    .interval_min = MQTT_DEFAULT_INTERVAL,
    .signal_level = 0,
    .last_error = ESP_OK,
};

static void set_state(mqtt_publisher_state_t state)
{
    if (s_lock && xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        s_status.state = state;
        s_status.revision++;
        xSemaphoreGive(s_lock);
    }
}

static void set_error(esp_err_t error)
{
    if (s_lock && xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        s_status.state = MQTT_PUBLISHER_ERROR;
        s_status.connected = false;
        s_status.last_error = error;
        s_status.revision++;
        xSemaphoreGive(s_lock);
    }
}

static void log_heap_state(const char *stage)
{
    ESP_LOGI(TAG,
             "Heap %s: free=%u, minimum=%u, largest=%u, internal_largest=%u",
             stage,
             (unsigned)esp_get_free_heap_size(),
             (unsigned)esp_get_minimum_free_heap_size(),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

static void mqtt_event_handler(void *handler_args, esp_event_base_t base,
                               int32_t event_id, void *event_data)
{
    (void)handler_args;
    (void)base;
    esp_mqtt_event_handle_t event = event_data;
    if (!event) {
        return;
    }

    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "MQTT over TLS connected");
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            s_status.state = MQTT_PUBLISHER_CONNECTED;
            s_status.connected = true;
            s_status.last_error = ESP_OK;
            s_status.error_type = MQTT_ERROR_TYPE_NONE;
            s_status.connect_return_code = 0;
            s_status.last_tls_error = 0;
            s_status.cert_verify_flags = 0;
            s_status.revision++;
            s_force_publish = true;
            xSemaphoreGive(s_lock);
        }
        break;

    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "MQTT disconnected");
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            s_status.connected = false;
            s_status.state = s_password_set ? MQTT_PUBLISHER_CONNECTING
                                            : MQTT_PUBLISHER_DISABLED;
            s_status.revision++;
            xSemaphoreGive(s_lock);
        }
        break;

    case MQTT_EVENT_PUBLISHED:
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            s_status.published_count++;
            s_status.last_error = ESP_OK;
            s_status.revision++;
            xSemaphoreGive(s_lock);
        }
        ESP_LOGI(TAG, "Broker acknowledged publication, msg_id=%d", event->msg_id);
        break;

    case MQTT_EVENT_ERROR:
        log_heap_state("after MQTT/TLS error");
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
            s_status.state = MQTT_PUBLISHER_ERROR;
            s_status.connected = false;
            s_status.last_error = ESP_FAIL;
            s_status.revision++;
            if (event->error_handle) {
                s_status.error_type = event->error_handle->error_type;
                s_status.connect_return_code = event->error_handle->connect_return_code;
                s_status.last_tls_error = event->error_handle->esp_tls_last_esp_err;
                s_status.cert_verify_flags = event->error_handle->esp_tls_cert_verify_flags;
            }
            xSemaphoreGive(s_lock);
        }
        if (event->error_handle) {
            if (event->error_handle->error_type == MQTT_ERROR_TYPE_TCP_TRANSPORT) {
                ESP_LOGW(TAG,
                         "MQTT transport/TLS error: esp_err=0x%X, stack=0x%X, "
                         "cert_verify_flags=0x%X, errno=%d, device_time=%lld",
                         event->error_handle->esp_tls_last_esp_err,
                         event->error_handle->esp_tls_stack_err,
                         event->error_handle->esp_tls_cert_verify_flags,
                         event->error_handle->esp_transport_sock_errno,
                         (long long)time(NULL));
            } else if (event->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED) {
                ESP_LOGW(TAG, "MQTT broker refused connection, code=%d",
                         event->error_handle->connect_return_code);
            }
        }
        break;

    default:
        break;
    }
}

static void stop_mqtt_client(void)
{
    esp_mqtt_client_handle_t client = s_client;
    s_client = NULL;
    if (!client) {
        return;
    }

    esp_mqtt_client_stop(client);
    esp_mqtt_client_destroy(client);
    if (s_lock && xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        s_status.connected = false;
        xSemaphoreGive(s_lock);
    }
}

static esp_err_t start_mqtt_client(void)
{
    char password[MQTT_PUBLISHER_PASSWORD_LEN + 1];
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (!s_password_set) {
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    strcpy(password, s_password);
    xSemaphoreGive(s_lock);

    const esp_mqtt_client_config_t config = {
        .broker = {
            .address = {
                .hostname = MQTT_BROKER_HOST,
                .transport = MQTT_TRANSPORT_OVER_SSL,
                .port = MQTT_BROKER_PORT,
            },
            .verification = {
                .certificate = (const char *)ca_crt_start,
                .certificate_len = 0,
            },
        },
        .credentials = {
            .username = s_username,
            .client_id = s_client_id,
            .authentication = {
                .password = password,
            },
        },
        .session = {
            .keepalive = 60,
        },
        .network = {
            .reconnect_timeout_ms = 10000,
            .timeout_ms = 15000,
        },
        .task = {
            .stack_size = 6144,
        },
    };

    ESP_LOGI(TAG, "Starting MQTTS client, user %s, topic %s", s_username, s_topic);
    log_heap_state("before MQTT/TLS");
    esp_mqtt_client_handle_t client = esp_mqtt_client_init(&config);
    memset(password, 0, sizeof(password));
    if (!client) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t ret = esp_mqtt_client_register_event(client, ESP_EVENT_ANY_ID,
                                                   mqtt_event_handler, NULL);
    if (ret != ESP_OK) {
        esp_mqtt_client_destroy(client);
        return ret;
    }

    s_client = client;
    set_state(MQTT_PUBLISHER_CONNECTING);
    ret = esp_mqtt_client_start(client);
    if (ret != ESP_OK) {
        s_client = NULL;
        esp_mqtt_client_destroy(client);
    }
    return ret;
}

static esp_err_t ensure_time_sync(void)
{
    if (s_time_synced) {
        return ESP_OK;
    }
    set_state(MQTT_PUBLISHER_SYNCING_TIME);

    if (!s_sntp_initialized) {
        esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG(MQTT_SNTP_SERVER);
        esp_err_t ret = esp_netif_sntp_init(&config);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "SNTP initialization failed: %s", esp_err_to_name(ret));
            return ret;
        }
        s_sntp_initialized = true;
    }

    esp_err_t ret = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(20000));
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "SNTP synchronization failed: %s", esp_err_to_name(ret));
        return ret;
    }

    s_time_synced = true;
    time_t now = time(NULL);
    struct tm utc_time;
    char time_text[32];
    gmtime_r(&now, &utc_time);
    strftime(time_text, sizeof(time_text), "%Y-%m-%d %H:%M:%S UTC", &utc_time);
    ESP_LOGI(TAG, "System time synchronized for TLS validation: %lld (%s)",
             (long long)now, time_text);
    return ESP_OK;
}

static esp_err_t publish_location(void)
{
    wifi_ap_record_t ap_info;
    esp_err_t ret = esp_wifi_sta_get_ap_info(&ap_info);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Cannot read connected AP RSSI: %s", esp_err_to_name(ret));
        return ret;
    }

    char payload[160];
    snprintf(payload, sizeof(payload),
             "{\"latitude\":55.168236,\"longitude\":30.209232,"
             "\"networkType\":\"Wi-Fi\",\"signalLevel\":%d}",
             ap_info.rssi);

    int msg_id = esp_mqtt_client_publish(s_client, s_topic, payload, 0, 1, 0);
    if (msg_id < 0) {
        ESP_LOGW(TAG, "MQTT publish failed, result=%d", msg_id);
        return ESP_FAIL;
    }

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
        s_status.signal_level = ap_info.rssi;
        s_status.last_error = ESP_OK;
        s_status.error_type = MQTT_ERROR_TYPE_NONE;
        s_status.connect_return_code = 0;
        s_status.last_tls_error = 0;
        s_status.cert_verify_flags = 0;
        s_status.revision++;
        xSemaphoreGive(s_lock);
    }
    ESP_LOGI(TAG, "Published msg_id=%d to %s: %s", msg_id, s_topic, payload);
    return ESP_OK;
}

static void mqtt_publisher_task(void *argument)
{
    (void)argument;
    uint32_t applied_revision = UINT32_MAX;
    TickType_t next_publish = 0;

    while (true) {
        wifi_manager_status_t wifi_status;
        wifi_manager_snapshot(NULL, 0, &wifi_status);

        uint32_t revision;
        bool password_set;
        bool connected;
        bool force_publish;
        uint32_t interval_min;
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) {
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }
        revision = s_config_revision;
        password_set = s_password_set;
        connected = s_status.connected;
        force_publish = s_force_publish;
        interval_min = s_interval_min;
        xSemaphoreGive(s_lock);

        if (revision != applied_revision) {
            stop_mqtt_client();
            applied_revision = revision;
            next_publish = 0;
        }

        if (!wifi_status.connected) {
            stop_mqtt_client();
            set_state(password_set ? MQTT_PUBLISHER_WAITING_WIFI : MQTT_PUBLISHER_DISABLED);
            next_publish = 0;
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }

        /* Synchronize the device clock whenever Wi-Fi is available, even without MQTT credentials. */
        esp_err_t ret = ensure_time_sync();
        if (ret != ESP_OK) {
            if (password_set) {
                set_error(ret);
            } else {
                set_state(MQTT_PUBLISHER_DISABLED);
            }
            vTaskDelay(pdMS_TO_TICKS(5000));
            continue;
        }

        if (!password_set) {
            stop_mqtt_client();
            set_state(MQTT_PUBLISHER_DISABLED);
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        if (!s_client) {
            ret = start_mqtt_client();
            if (ret != ESP_OK) {
                set_error(ret);
                vTaskDelay(pdMS_TO_TICKS(5000));
                continue;
            }
            next_publish = 0;
            vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        TickType_t now = xTaskGetTickCount();
        if (connected && (force_publish || next_publish == 0 ||
                          (int32_t)(now - next_publish) >= 0)) {
            ret = publish_location();
            if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) == pdTRUE) {
                if (ret == ESP_OK) {
                    s_force_publish = false;
                    s_status.state = MQTT_PUBLISHER_CONNECTED;
                } else {
                    s_status.state = MQTT_PUBLISHER_ERROR;
                    s_status.last_error = ret;
                }
                interval_min = s_interval_min;
                s_status.revision++;
                xSemaphoreGive(s_lock);
            }
            next_publish = now + pdMS_TO_TICKS(ret == ESP_OK ? interval_min * 60000UL
                                                               : 10000UL);
        } else if (!connected) {
            next_publish = 0;
        }

        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

esp_err_t mqtt_publisher_init(void)
{
    if (s_lock) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t mac[6];
    esp_err_t ret = esp_read_mac(mac, ESP_MAC_WIFI_STA);
    if (ret != ESP_OK) {
        return ret;
    }
    snprintf(s_username, sizeof(s_username), "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    snprintf(s_topic, sizeof(s_topic), "devices/%s/gps", s_username);
    snprintf(s_client_id, sizeof(s_client_id), "onx3248g035-%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) {
        return ESP_ERR_NO_MEM;
    }
    strcpy(s_status.topic, s_topic);

    BaseType_t created = xTaskCreate(mqtt_publisher_task, "mqtt_publisher",
                                     6144, NULL, 3, NULL);
    if (created != pdPASS) {
        vSemaphoreDelete(s_lock);
        s_lock = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t mqtt_publisher_set_password(const char *password)
{
    if (!s_lock || !password) {
        return ESP_ERR_INVALID_ARG;
    }
    size_t length = strnlen(password, sizeof(s_password));
    if (length >= sizeof(s_password)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    memset(s_password, 0, sizeof(s_password));
    if (length > 0) {
        memcpy(s_password, password, length);
    }
    s_password_set = length > 0;
    s_config_revision++;
    s_force_publish = true;
    s_status.password_configured = s_password_set;
    s_status.state = s_password_set ? MQTT_PUBLISHER_WAITING_WIFI
                                    : MQTT_PUBLISHER_DISABLED;
    s_status.connected = false;
    s_status.last_error = ESP_OK;
    s_status.error_type = MQTT_ERROR_TYPE_NONE;
    s_status.connect_return_code = 0;
    s_status.last_tls_error = 0;
    s_status.revision++;
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

esp_err_t mqtt_publisher_set_interval_min(uint32_t interval_min)
{
    if (!s_lock || interval_min < 1 || interval_min > 1440) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (s_interval_min != interval_min) {
        s_interval_min = interval_min;
        s_status.interval_min = interval_min;
        s_force_publish = true;
        s_status.revision++;
    }
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

void mqtt_publisher_snapshot(mqtt_publisher_status_t *status)
{
    if (!status) {
        return;
    }
    if (!s_lock || xSemaphoreTake(s_lock, pdMS_TO_TICKS(100)) != pdTRUE) {
        memset(status, 0, sizeof(*status));
        status->state = MQTT_PUBLISHER_DISABLED;
        status->interval_min = MQTT_DEFAULT_INTERVAL;
        status->last_error = ESP_OK;
        return;
    }
    *status = s_status;
    xSemaphoreGive(s_lock);
}
