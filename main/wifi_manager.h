#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <esp_err.h>
#include <esp_wifi_types.h>

#define WIFI_MANAGER_MAX_SCAN_RESULTS 24

typedef enum {
    WIFI_MANAGER_SCAN_IDLE = 0,
    WIFI_MANAGER_SCAN_RUNNING,
    WIFI_MANAGER_SCAN_DONE,
    WIFI_MANAGER_SCAN_FAILED,
} wifi_manager_scan_state_t;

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

/**
 * @brief Stop SoftAP provisioning if it is running.
 *
 * The stop completes asynchronously; wait until the state is no longer
 * WIFI_MGR_STATE_PROVISIONING before starting a scan.
 */
esp_err_t wifi_manager_stop_setup(void);

/**
 * @brief Start a passive Wi-Fi scan. Results are delivered via WIFI_EVENT.
 *
 * Returns ESP_ERR_INVALID_STATE while SoftAP provisioning is active; stop it
 * with wifi_manager_stop_setup() first.
 */
esp_err_t wifi_manager_scan_start(void);

wifi_manager_scan_state_t wifi_manager_scan_state(void);

/** Number of deduplicated scan results, or zero if no scan is ready. */
uint16_t wifi_manager_scan_count(void);

/** Copy one scan result. Only valid while the scan state is DONE. */
bool wifi_manager_scan_get_result(uint16_t index, wifi_ap_record_t *result);

/**
 * @brief Connect using credentials supplied from the on-device UI.
 *
 * An empty password is used for an open network. The credentials are saved
 * to NVS by the Wi-Fi driver.
 */
esp_err_t wifi_manager_connect(const char *ssid, const char *password);

/**
 * @brief Restart SNTP and request an immediate time sync.
 *
 * Requires Wi-Fi STA connectivity.
 */
esp_err_t wifi_manager_sync_time(void);

/** Number of completed SNTP sync events since boot. */
uint32_t wifi_manager_ntp_sync_count(void);
