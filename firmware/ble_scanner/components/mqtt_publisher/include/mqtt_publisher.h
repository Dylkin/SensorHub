#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MQTT_PUBLISHER_PASSWORD_LEN 128

typedef enum {
    MQTT_PUBLISHER_DISABLED = 0,
    MQTT_PUBLISHER_WAITING_WIFI,
    MQTT_PUBLISHER_SYNCING_TIME,
    MQTT_PUBLISHER_CONNECTING,
    MQTT_PUBLISHER_CONNECTED,
    MQTT_PUBLISHER_ERROR,
} mqtt_publisher_state_t;

typedef struct {
    mqtt_publisher_state_t state;
    bool password_configured;
    bool connected;
    uint32_t interval_min;
    uint32_t published_count;
    char topic[64];
    int signal_level;
    esp_err_t last_error;
    int error_type;
    int connect_return_code;
    int last_tls_error;
    int cert_verify_flags;
    uint32_t revision;
} mqtt_publisher_status_t;

/** Initialize the MQTT/TLS publisher using the Wi-Fi station MAC as its identity. */
esp_err_t mqtt_publisher_init(void);

/** Apply a new broker password. An empty string disables publishing. */
esp_err_t mqtt_publisher_set_password(const char *password);

/** Set the publication interval in minutes (1-1440). */
esp_err_t mqtt_publisher_set_interval_min(uint32_t interval_min);

/** Copy the current connection and publication status. Passwords are never returned. */
void mqtt_publisher_snapshot(mqtt_publisher_status_t *status);

#ifdef __cplusplus
}
#endif
