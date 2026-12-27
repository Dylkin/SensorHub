#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define WIFI_MANAGER_MAX_NETWORKS 20
#define WIFI_MANAGER_SSID_LEN     33
#define WIFI_MANAGER_IP_LEN       16

typedef enum {
    WIFI_MANAGER_STATE_UNINITIALIZED = 0,
    WIFI_MANAGER_STATE_STARTING,
    WIFI_MANAGER_STATE_SCANNING,
    WIFI_MANAGER_STATE_SCAN_READY,
    WIFI_MANAGER_STATE_CONNECTING,
    WIFI_MANAGER_STATE_CONNECTED,
    WIFI_MANAGER_STATE_DISCONNECTED,
    WIFI_MANAGER_STATE_ERROR,
} wifi_manager_state_t;

typedef struct {
    char ssid[WIFI_MANAGER_SSID_LEN];
    int8_t rssi;
    uint8_t channel;
    bool secured;
} wifi_manager_network_t;

typedef struct {
    wifi_manager_state_t state;
    bool connected;
    char connected_ssid[WIFI_MANAGER_SSID_LEN];
    char ip[WIFI_MANAGER_IP_LEN];
    int disconnect_reason;
    uint32_t revision;
} wifi_manager_status_t;

/** Initialize the Wi-Fi station and start the first asynchronous network scan. */
esp_err_t wifi_manager_init(void);

/** Start an asynchronous scan for nearby WPA/WPA2/WPA3 and open networks. */
esp_err_t wifi_manager_start_scan(void);

/** Connect to the selected SSID. The password is never logged or persisted by this module. */
esp_err_t wifi_manager_connect(const char *ssid, const char *password);

/** Copy a consistent snapshot of the connection state and RSSI-sorted network list. */
size_t wifi_manager_snapshot(wifi_manager_network_t *out, size_t max_networks,
                             wifi_manager_status_t *status);

#ifdef __cplusplus
}
#endif
