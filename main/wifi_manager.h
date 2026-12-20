#pragma once

#include <stdbool.h>
#include <esp_err.h>

typedef enum {
    WIFI_MGR_STATE_STARTING = 0,
    WIFI_MGR_STATE_UNPROVISIONED,
    WIFI_MGR_STATE_PROVISIONING,
    WIFI_MGR_STATE_CONNECTING,
    WIFI_MGR_STATE_CONNECTED,
    WIFI_MGR_STATE_DISCONNECTED,
    WIFI_MGR_STATE_SETUP_FAILED,
    WIFI_MGR_STATE_UNAVAILABLE,
} wifi_manager_state_t;

typedef struct {
    wifi_manager_state_t state;
    bool setup_failed;
    char ssid[33];
    char ip[16];
    char ap_ssid[33];
    char pop[65];
    char message[96];
} wifi_manager_status_t;

/**
 * @brief Initialize the ESP-Hosted Wi-Fi link.
 *
 * If the device is provisioned, starts the station and connects using the
 * saved credentials. Otherwise the SoftAP provisioning service is started
 * automatically.
 */
esp_err_t wifi_manager_init(void);

/**
 * @brief Copy the latest Wi-Fi state. Safe to call from any task.
 */
void wifi_manager_get_status(wifi_manager_status_t *status);

bool wifi_manager_is_connected(void);

/**
 * @brief Start (or restart) SoftAP provisioning.
 *
 * The provisioning network, password and PoP are included in the status
 * structure returned by wifi_manager_get_status().
 */
esp_err_t wifi_manager_start_setup(void);
