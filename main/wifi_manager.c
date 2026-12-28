#include "wifi_manager.h"

#include <stdio.h>
#include <string.h>
#include <sys/time.h>

#include "esp_event.h"
#include "esp_hosted.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_wifi_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hosted_init.h"
#include "network_provisioning/manager.h"
#include "network_provisioning/scheme_softap.h"
#include "sdkconfig.h"

_Static_assert(sizeof(CONFIG_APP_PROV_POP) - 1 >= 1 &&
                   sizeof(CONFIG_APP_PROV_POP) - 1 <= 64,
               "CONFIG_APP_PROV_POP must be between 1 and 64 characters");

static const char *TAG = "wifi_manager";

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static wifi_manager_status_t s_status;
static esp_timer_handle_t s_retry_timer;
static char s_service_name[33];

static bool s_inited;
static bool s_provisioning;
static bool s_prov_initialized;
static bool s_has_credentials;
static bool s_sntp_started;
static volatile uint32_t s_ntp_sync_count;
static bool s_ui_connect;
static wifi_manager_scan_state_t s_scan_state = WIFI_MANAGER_SCAN_IDLE;
static wifi_ap_record_t s_scan_results[WIFI_MANAGER_MAX_SCAN_RESULTS];
static uint16_t s_scan_count;

static bool flag_get(bool *flag)
{
    taskENTER_CRITICAL(&s_lock);
    bool value = *flag;
    taskEXIT_CRITICAL(&s_lock);
    return value;
}

static wifi_manager_state_t state_get(void)
{
    taskENTER_CRITICAL(&s_lock);
    wifi_manager_state_t state = s_status.state;
    taskEXIT_CRITICAL(&s_lock);
    return state;
}

static void update_state(wifi_manager_state_t state, const char *message)
{
    taskENTER_CRITICAL(&s_lock);
    s_status.state = state;
    if (message == NULL) {
        s_status.message[0] = '\0';
    } else {
        snprintf(s_status.message, sizeof(s_status.message), "%s", message);
    }
    taskEXIT_CRITICAL(&s_lock);
}

static void update_state_keep_message(wifi_manager_state_t state)
{
    taskENTER_CRITICAL(&s_lock);
    s_status.state = state;
    taskEXIT_CRITICAL(&s_lock);
}

static void update_ssid(const char *ssid)
{
    taskENTER_CRITICAL(&s_lock);
    if (ssid == NULL) {
        s_status.ssid[0] = '\0';
    } else {
        snprintf(s_status.ssid, sizeof(s_status.ssid), "%s", ssid);
    }
    taskEXIT_CRITICAL(&s_lock);
}

static void update_ip(const char *ip)
{
    taskENTER_CRITICAL(&s_lock);
    if (ip == NULL) {
        s_status.ip[0] = '\0';
    } else {
        snprintf(s_status.ip, sizeof(s_status.ip), "%s", ip);
    }
    taskEXIT_CRITICAL(&s_lock);
}

static void clear_station_info(void)
{
    taskENTER_CRITICAL(&s_lock);
    s_status.ssid[0] = '\0';
    s_status.ip[0] = '\0';
    taskEXIT_CRITICAL(&s_lock);
}

static void scan_store_results(void)
{
    taskENTER_CRITICAL(&s_lock);
    bool ours = s_scan_state == WIFI_MANAGER_SCAN_RUNNING;
    taskEXIT_CRITICAL(&s_lock);
    if (!ours) {
        return;
    }

    uint16_t count = 0;
    esp_err_t err = esp_wifi_scan_get_ap_num(&count);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not read scan result count: %s", esp_err_to_name(err));
        taskENTER_CRITICAL(&s_lock);
        s_scan_count = 0;
        s_scan_state = WIFI_MANAGER_SCAN_FAILED;
        taskEXIT_CRITICAL(&s_lock);
        return;
    }

    if (count > WIFI_MANAGER_MAX_SCAN_RESULTS) {
        count = WIFI_MANAGER_MAX_SCAN_RESULTS;
    }
    if (count > 0) {
        err = esp_wifi_scan_get_ap_records(&count, s_scan_results);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Could not read scan results: %s", esp_err_to_name(err));
        }
    }
    if (err != ESP_OK) {
        taskENTER_CRITICAL(&s_lock);
        s_scan_count = 0;
        s_scan_state = WIFI_MANAGER_SCAN_FAILED;
        taskEXIT_CRITICAL(&s_lock);
        return;
    }

    /* Collapse multiple BSSIDs with the same SSID, keeping the strongest. */
    uint16_t unique = 0;
    for (uint16_t i = 0; i < count; ++i) {
        if (s_scan_results[i].ssid[0] == '\0') {
            continue;
        }
        bool merged = false;
        for (uint16_t j = 0; j < unique; ++j) {
            if (strncmp((const char *)s_scan_results[j].ssid,
                        (const char *)s_scan_results[i].ssid,
                        sizeof(s_scan_results[j].ssid)) == 0) {
                if (s_scan_results[i].rssi > s_scan_results[j].rssi) {
                    s_scan_results[j] = s_scan_results[i];
                }
                merged = true;
                break;
            }
        }
        if (!merged) {
            s_scan_results[unique++] = s_scan_results[i];
        }
    }
    count = unique;

    /* Strongest networks first. */
    for (uint16_t i = 1; i < count; ++i) {
        wifi_ap_record_t key = s_scan_results[i];
        int j = (int)i - 1;
        while (j >= 0 && s_scan_results[j].rssi < key.rssi) {
            s_scan_results[j + 1] = s_scan_results[j];
            --j;
        }
        s_scan_results[j + 1] = key;
    }

    taskENTER_CRITICAL(&s_lock);
    s_scan_count = count;
    s_scan_state = WIFI_MANAGER_SCAN_DONE;
    taskEXIT_CRITICAL(&s_lock);
    ESP_LOGI(TAG, "Scan found %u networks", (unsigned)count);
}

static void schedule_reconnect(uint32_t delay_ms)
{
    if (s_retry_timer == NULL) {
        return;
    }

    esp_timer_stop(s_retry_timer);
    esp_err_t err = esp_timer_start_once(s_retry_timer, (uint64_t)delay_ms * 1000);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not schedule reconnect: %s", esp_err_to_name(err));
    }
}

static void sntp_sync_cb(struct timeval *tv)
{
    (void)tv;
    s_ntp_sync_count++;
}

static void start_sntp(void)
{
    if (s_sntp_started) {
        return;
    }

    esp_sntp_config_t config = ESP_NETIF_SNTP_DEFAULT_CONFIG(CONFIG_APP_NTP_SERVER);
    config.sync_cb = sntp_sync_cb;
    esp_err_t err = esp_netif_sntp_init(&config);
    if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
        s_sntp_started = true;
        ESP_LOGI(TAG, "SNTP started (%s)", CONFIG_APP_NTP_SERVER);
    } else {
        ESP_LOGW(TAG, "Could not start SNTP: %s", esp_err_to_name(err));
    }
}

static void retry_timer_cb(void *arg)
{
    (void)arg;
    if (flag_get(&s_provisioning) || !flag_get(&s_has_credentials)) {
        return;
    }
    if (state_get() == WIFI_MGR_STATE_CONNECTED) {
        return;
    }

    update_state(WIFI_MGR_STATE_CONNECTING, "Connecting to Wi-Fi...");
    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_connect failed: %s", esp_err_to_name(err));
        update_state(WIFI_MGR_STATE_DISCONNECTED, "Could not connect. Retrying...");
        schedule_reconnect(5000);
    }
}

static esp_err_t start_provisioning_service(void)
{
    if (flag_get(&s_provisioning)) {
        return ESP_ERR_INVALID_STATE;
    }

    clear_station_info();

    taskENTER_CRITICAL(&s_lock);
    s_provisioning = true;
    s_has_credentials = false;
    s_status.setup_failed = false;
    taskEXIT_CRITICAL(&s_lock);

    update_state(WIFI_MGR_STATE_PROVISIONING, "Waiting for Wi-Fi credentials...");

    esp_err_t err = network_prov_mgr_start_provisioning(
        NETWORK_PROV_SECURITY_1,
        (const void *)CONFIG_APP_PROV_POP,
        s_service_name,
        NULL);
    if (err != ESP_OK) {
        taskENTER_CRITICAL(&s_lock);
        s_provisioning = false;
        taskEXIT_CRITICAL(&s_lock);
        update_state(WIFI_MGR_STATE_SETUP_FAILED, "Could not start Wi-Fi setup. Try again.");
        ESP_LOGE(TAG, "Could not start provisioning: %s", esp_err_to_name(err));
    }
    return err;
}

static void event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;

    if (base == NETWORK_PROV_EVENT) {
        switch (id) {
        case NETWORK_PROV_START:
            taskENTER_CRITICAL(&s_lock);
            s_provisioning = true;
            s_ui_connect = false;
            taskEXIT_CRITICAL(&s_lock);
            update_state(WIFI_MGR_STATE_PROVISIONING, "Waiting for Wi-Fi credentials...");
            break;

        case NETWORK_PROV_WIFI_CRED_RECV: {
            wifi_sta_config_t *config = (wifi_sta_config_t *)data;
            if (config != NULL) {
                update_ssid((const char *)config->ssid);
                ESP_LOGI(TAG, "Received credentials for SSID %s", config->ssid);
            }
            taskENTER_CRITICAL(&s_lock);
            s_has_credentials = true;
            s_status.setup_failed = false;
            taskEXIT_CRITICAL(&s_lock);
            update_ip(NULL);
            update_state(WIFI_MGR_STATE_CONNECTING, "Connecting to your Wi-Fi network...");
            break;
        }

        case NETWORK_PROV_WIFI_CRED_FAIL: {
            network_prov_wifi_sta_fail_reason_t *reason =
                (network_prov_wifi_sta_fail_reason_t *)data;
            bool ui_connect;
            taskENTER_CRITICAL(&s_lock);
            ui_connect = s_ui_connect;
            s_has_credentials = false;
            s_status.setup_failed = true;
            s_ui_connect = false;
            taskEXIT_CRITICAL(&s_lock);
            update_state(ui_connect ? WIFI_MGR_STATE_SETUP_FAILED
                                    : WIFI_MGR_STATE_PROVISIONING,
                         (reason != NULL && *reason == NETWORK_PROV_WIFI_STA_AUTH_ERROR)
                             ? "Authentication failed. Check the Wi-Fi password."
                             : "Wi-Fi network not found. Check the SSID.");
            /* Stop the SoftAP service so the user can start setup again. */
            network_prov_mgr_stop_provisioning();
            break;
        }

        case NETWORK_PROV_WIFI_CRED_SUCCESS:
            taskENTER_CRITICAL(&s_lock);
            s_has_credentials = true;
            s_status.setup_failed = false;
            taskEXIT_CRITICAL(&s_lock);
            if (state_get() != WIFI_MGR_STATE_CONNECTED) {
                update_state(WIFI_MGR_STATE_CONNECTING, "Connected. Waiting for an IP address...");
            }
            break;

        case NETWORK_PROV_END: {
            bool deinit;
            bool setup_failed;
            taskENTER_CRITICAL(&s_lock);
            s_provisioning = false;
            deinit = s_prov_initialized;
            s_prov_initialized = false;
            setup_failed = s_status.setup_failed;
            s_ui_connect = false;
            taskEXIT_CRITICAL(&s_lock);

            if (deinit) {
                esp_err_t deinit_err = network_prov_mgr_deinit();
                if (deinit_err != ESP_OK) {
                    ESP_LOGW(TAG, "Provisioning deinit failed: %s", esp_err_to_name(deinit_err));
                }
            }

            if (!flag_get(&s_has_credentials)) {
                if (state_get() == WIFI_MGR_STATE_PROVISIONING) {
                    if (setup_failed) {
                        update_state_keep_message(WIFI_MGR_STATE_SETUP_FAILED);
                    } else {
                        update_state(WIFI_MGR_STATE_UNPROVISIONED,
                                     "Wi-Fi setup ended before credentials were received.");
                    }
                }
            } else if (state_get() != WIFI_MGR_STATE_CONNECTED) {
                update_state(WIFI_MGR_STATE_CONNECTING, "Connecting to Wi-Fi...");
                schedule_reconnect(1500);
            }
            break;
        }

        default:
            break;
        }
        return;
    }

    if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_SCAN_DONE:
            scan_store_results();
            break;

        case WIFI_EVENT_STA_START:
            if (!flag_get(&s_provisioning)) {
                if (flag_get(&s_has_credentials)) {
                    update_state(WIFI_MGR_STATE_CONNECTING, "Connecting to Wi-Fi...");
                    esp_wifi_connect();
                } else {
                    update_state(WIFI_MGR_STATE_UNPROVISIONED, "Tap Set up Wi-Fi to connect.");
                }
            }
            break;

        case WIFI_EVENT_STA_CONNECTED: {
            wifi_event_sta_connected_t *event = (wifi_event_sta_connected_t *)data;
            if (event != NULL) {
                char ssid[sizeof(s_status.ssid)];
                size_t length = event->ssid_len;
                if (length >= sizeof(ssid)) {
                    length = sizeof(ssid) - 1;
                }
                memcpy(ssid, event->ssid, length);
                ssid[length] = '\0';
                update_ssid(ssid);
            }
            if (!flag_get(&s_provisioning)) {
                update_state(WIFI_MGR_STATE_CONNECTING, "Connected. Waiting for an IP address...");
            }
            break;
        }

        case WIFI_EVENT_STA_DISCONNECTED:
            if (flag_get(&s_provisioning)) {
                break;
            }
            update_ip(NULL);
            if (flag_get(&s_has_credentials)) {
                update_state(WIFI_MGR_STATE_DISCONNECTED, "Disconnected. Reconnecting...");
                schedule_reconnect(5000);
            } else {
                wifi_manager_state_t state = state_get();
                if (state != WIFI_MGR_STATE_SETUP_FAILED && state != WIFI_MGR_STATE_UNAVAILABLE) {
                    update_state(WIFI_MGR_STATE_UNPROVISIONED, "Tap Set up Wi-Fi to connect.");
                }
            }
            break;

        default:
            break;
        }
        return;
    }

    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)data;
        if (event != NULL) {
            char ip[sizeof(s_status.ip)];
            esp_ip4addr_ntoa(&event->ip_info.ip, ip, sizeof(ip));
            update_ip(ip);
            if (s_retry_timer != NULL) {
                esp_timer_stop(s_retry_timer);
            }
            update_state(WIFI_MGR_STATE_CONNECTED, "Connected.");
            taskENTER_CRITICAL(&s_lock);
            s_status.setup_failed = false;
            bool ui_connect = s_ui_connect;
            s_ui_connect = false;
            taskEXIT_CRITICAL(&s_lock);
            start_sntp();
            if (ui_connect && flag_get(&s_provisioning)) {
                ESP_LOGI(TAG, "Stopping phone provisioning after on-device connect");
                network_prov_mgr_stop_provisioning();
            }
        }
    }
}

void wifi_manager_get_status(wifi_manager_status_t *status)
{
    if (status == NULL) {
        return;
    }

    taskENTER_CRITICAL(&s_lock);
    *status = s_status;
    taskEXIT_CRITICAL(&s_lock);
}

bool wifi_manager_is_connected(void)
{
    return state_get() == WIFI_MGR_STATE_CONNECTED;
}

esp_err_t wifi_manager_start_setup(void)
{
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    if (flag_get(&s_provisioning)) {
        return ESP_ERR_INVALID_STATE;
    }

    if (s_prov_initialized) {
        network_prov_mgr_deinit();
        s_prov_initialized = false;
    }

    network_prov_mgr_config_t config = {
        .scheme = network_prov_scheme_softap,
        .scheme_event_handler = NETWORK_PROV_EVENT_HANDLER_NONE,
        .app_event_handler = NETWORK_PROV_EVENT_HANDLER_NONE,
    };
    esp_err_t err = network_prov_mgr_init(config);
    if (err != ESP_OK) {
        update_state(WIFI_MGR_STATE_SETUP_FAILED, "Could not start Wi-Fi setup. Try again.");
        ESP_LOGE(TAG, "network_prov_mgr_init failed: %s", esp_err_to_name(err));
        return err;
    }
    s_prov_initialized = true;

    err = start_provisioning_service();
    if (err != ESP_OK && s_prov_initialized) {
        network_prov_mgr_deinit();
        s_prov_initialized = false;
    }
    return err;
}

esp_err_t wifi_manager_stop_setup(void)
{
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!flag_get(&s_provisioning)) {
        return ESP_ERR_INVALID_STATE;
    }

    ESP_LOGI(TAG, "Stopping SoftAP provisioning");
    network_prov_mgr_stop_provisioning();
    return ESP_OK;
}

esp_err_t wifi_manager_sync_time(void)
{
    if (!wifi_manager_is_connected()) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_sntp_started) {
        start_sntp();
        return s_sntp_started ? ESP_OK : ESP_FAIL;
    }
    return esp_netif_sntp_start();
}

uint32_t wifi_manager_ntp_sync_count(void)
{
    return s_ntp_sync_count;
}

esp_err_t wifi_manager_scan_start(void)
{
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    if (flag_get(&s_provisioning)) {
        return ESP_ERR_INVALID_STATE;
    }

    taskENTER_CRITICAL(&s_lock);
    if (s_scan_state == WIFI_MANAGER_SCAN_RUNNING) {
        taskEXIT_CRITICAL(&s_lock);
        return ESP_ERR_INVALID_STATE;
    }
    s_scan_state = WIFI_MANAGER_SCAN_RUNNING;
    s_scan_count = 0;
    taskEXIT_CRITICAL(&s_lock);

    wifi_mode_t mode = WIFI_MODE_NULL;
    esp_err_t err = esp_wifi_get_mode(&mode);
    if (err == ESP_OK) {
        if (mode == WIFI_MODE_NULL) {
            err = esp_wifi_set_mode(WIFI_MODE_STA);
        } else if (mode == WIFI_MODE_AP) {
            esp_wifi_stop();
            err = esp_wifi_set_mode(WIFI_MODE_APSTA);
        }
    }

    wifi_scan_config_t scan_config = {
        .ssid = NULL,
        .bssid = NULL,
        .channel = 0,
        .show_hidden = false,
        /* Passive scanning avoids transmit bursts and lowers peak current. */
        .scan_type = WIFI_SCAN_TYPE_PASSIVE,
        .scan_time = {
            .passive = 120,
        },
    };

    if (err == ESP_OK) {
        err = esp_wifi_scan_start(&scan_config, false);
    }
    if (err == ESP_ERR_WIFI_NOT_STARTED) {
        err = esp_wifi_start();
        if (err == ESP_OK) {
            err = esp_wifi_scan_start(&scan_config, false);
        }
    }
    if (err != ESP_OK) {
        taskENTER_CRITICAL(&s_lock);
        s_scan_count = 0;
        s_scan_state = WIFI_MANAGER_SCAN_FAILED;
        taskEXIT_CRITICAL(&s_lock);
        ESP_LOGW(TAG, "Wi-Fi scan failed: %s", esp_err_to_name(err));
    }
    return err;
}

wifi_manager_scan_state_t wifi_manager_scan_state(void)
{
    taskENTER_CRITICAL(&s_lock);
    wifi_manager_scan_state_t state = s_scan_state;
    taskEXIT_CRITICAL(&s_lock);
    return state;
}

uint16_t wifi_manager_scan_count(void)
{
    taskENTER_CRITICAL(&s_lock);
    uint16_t count = s_scan_state == WIFI_MANAGER_SCAN_DONE ? s_scan_count : 0;
    taskEXIT_CRITICAL(&s_lock);
    return count;
}

bool wifi_manager_scan_get_result(uint16_t index, wifi_ap_record_t *result)
{
    if (result == NULL) {
        return false;
    }
    taskENTER_CRITICAL(&s_lock);
    bool ok = s_scan_state == WIFI_MANAGER_SCAN_DONE && index < s_scan_count;
    if (ok) {
        *result = s_scan_results[index];
    }
    taskEXIT_CRITICAL(&s_lock);
    return ok;
}

esp_err_t wifi_manager_connect(const char *ssid, const char *password)
{
    if (!s_inited || ssid == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    size_t ssid_len = strlen(ssid);
    size_t pass_len = password != NULL ? strlen(password) : 0;
    if (ssid_len == 0 || ssid_len > 32 || pass_len > 64) {
        return ESP_ERR_INVALID_ARG;
    }

    wifi_config_t config = {0};
    memcpy(config.sta.ssid, ssid, ssid_len);
    if (pass_len > 0) {
        memcpy(config.sta.password, password, pass_len);
    }
    ESP_LOGI(TAG, "Connecting to SSID %s", ssid);

    if (flag_get(&s_provisioning)) {
        esp_err_t err = network_prov_mgr_configure_wifi_sta(&config);
        if (err == ESP_OK) {
            taskENTER_CRITICAL(&s_lock);
            s_ui_connect = true;
            taskEXIT_CRITICAL(&s_lock);
            update_ssid(ssid);
            update_ip(NULL);
            update_state(WIFI_MGR_STATE_CONNECTING, "Connecting to your Wi-Fi network...");
        }
        return err;
    }

    wifi_mode_t mode = WIFI_MODE_NULL;
    esp_err_t err = esp_wifi_get_mode(&mode);
    if (err == ESP_OK) {
        if (mode == WIFI_MODE_NULL) {
            err = esp_wifi_set_mode(WIFI_MODE_STA);
        } else if (mode == WIFI_MODE_AP) {
            esp_wifi_stop();
            err = esp_wifi_set_mode(WIFI_MODE_STA);
        }
    }
    if (err == ESP_OK) {
        err = esp_wifi_set_storage(WIFI_STORAGE_FLASH);
    }
    if (err == ESP_OK) {
        err = esp_wifi_set_config(WIFI_IF_STA, &config);
    }
    if (err == ESP_OK) {
        if (s_retry_timer != NULL) {
            esp_timer_stop(s_retry_timer);
        }
        taskENTER_CRITICAL(&s_lock);
        s_has_credentials = true;
        s_ui_connect = false;
        s_status.setup_failed = false;
        taskEXIT_CRITICAL(&s_lock);
        update_ssid(ssid);
        update_ip(NULL);
        update_state(WIFI_MGR_STATE_CONNECTING, "Connecting to Wi-Fi...");
        esp_wifi_disconnect();
        err = esp_wifi_connect();
        if (err == ESP_ERR_WIFI_NOT_STARTED) {
            err = esp_wifi_start();
            if (err == ESP_OK) {
                err = esp_wifi_connect();
            }
        }
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not connect to %s: %s", ssid, esp_err_to_name(err));
    }
    return err;
}

esp_err_t wifi_manager_init(void)
{
    if (s_inited) {
        return ESP_OK;
    }

    /* The esp_hosted constructor's early call was deferred (see
     * hosted_init.c). Allow the real initialization now that app_main has
     * powered the C6. */
    hosted_init_after_c6_power();
    esp_err_t err = esp_hosted_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_hosted_init failed: %s", esp_err_to_name(err));
        update_state(WIFI_MGR_STATE_UNAVAILABLE, "Wi-Fi co-processor did not start.");
        return err;
    }

    err = esp_netif_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_netif_init failed: %s", esp_err_to_name(err));
        update_state(WIFI_MGR_STATE_UNAVAILABLE, "Wi-Fi network stack failed to start.");
        return err;
    }

    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Event loop creation failed: %s", esp_err_to_name(err));
        update_state(WIFI_MGR_STATE_UNAVAILABLE, "Wi-Fi event loop failed to start.");
        return err;
    }

    esp_netif_t *sta_netif = esp_netif_create_default_wifi_sta();
    esp_netif_t *ap_netif = esp_netif_create_default_wifi_ap();
    if (sta_netif == NULL || ap_netif == NULL) {
        ESP_LOGE(TAG, "Could not create Wi-Fi network interfaces");
        update_state(WIFI_MGR_STATE_UNAVAILABLE, "Wi-Fi network interfaces failed to start.");
        return ESP_FAIL;
    }

    wifi_init_config_t wifi_config = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&wifi_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init failed: %s", esp_err_to_name(err));
        update_state(WIFI_MGR_STATE_UNAVAILABLE, "Wi-Fi co-processor did not start.");
        return err;
    }

    esp_timer_create_args_t timer_args = {
        .callback = retry_timer_cb,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "wifi_retry",
        .skip_unhandled_events = true,
    };
    err = esp_timer_create(&timer_args, &s_retry_timer);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Reconnect timer creation failed: %s", esp_err_to_name(err));
        update_state(WIFI_MGR_STATE_UNAVAILABLE, "Wi-Fi reconnect timer failed to start.");
        return err;
    }

    uint8_t mac[6] = {0};
    if (esp_wifi_get_mac(WIFI_IF_STA, mac) != ESP_OK) {
        ESP_LOGW(TAG, "Could not read the C6 Wi-Fi MAC; using PROV_000000");
        memset(mac, 0, sizeof(mac));
    }
    /* Keep the conventional PROV_ prefix so the Espressif provisioning apps
     * can discover the SoftAP. */
    snprintf(s_service_name, sizeof(s_service_name), "PROV_%02X%02X%02X",
             mac[3], mac[4], mac[5]);

    taskENTER_CRITICAL(&s_lock);
    s_status.state = WIFI_MGR_STATE_STARTING;
    snprintf(s_status.ap_ssid, sizeof(s_status.ap_ssid), "%s", s_service_name);
    snprintf(s_status.pop, sizeof(s_status.pop), "%s", CONFIG_APP_PROV_POP);
    s_status.message[0] = '\0';
    taskEXIT_CRITICAL(&s_lock);

    esp_event_handler_instance_t wifi_events;
    esp_event_handler_instance_t ip_events;
    esp_event_handler_instance_t prov_events;
    err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, event_handler, NULL, &wifi_events);
    if (err == ESP_OK) {
        err = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, event_handler, NULL, &ip_events);
    }
    if (err == ESP_OK) {
        err = esp_event_handler_instance_register(NETWORK_PROV_EVENT, ESP_EVENT_ANY_ID,
                                                  event_handler, NULL, &prov_events);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not register Wi-Fi event handlers: %s", esp_err_to_name(err));
        update_state(WIFI_MGR_STATE_UNAVAILABLE, "Wi-Fi event handlers failed to start.");
        return err;
    }

    network_prov_mgr_config_t prov_config = {
        .scheme = network_prov_scheme_softap,
        .scheme_event_handler = NETWORK_PROV_EVENT_HANDLER_NONE,
        .app_event_handler = NETWORK_PROV_EVENT_HANDLER_NONE,
    };
    err = network_prov_mgr_init(prov_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "network_prov_mgr_init failed: %s", esp_err_to_name(err));
        update_state(WIFI_MGR_STATE_UNAVAILABLE, "Wi-Fi provisioning failed to start.");
        return err;
    }
    s_prov_initialized = true;

    bool provisioned = false;
    err = network_prov_mgr_is_wifi_provisioned(&provisioned);
    if (err != ESP_OK) {
        network_prov_mgr_deinit();
        s_prov_initialized = false;
        ESP_LOGE(TAG, "Could not read provisioning state: %s", esp_err_to_name(err));
        update_state(WIFI_MGR_STATE_UNAVAILABLE, "Wi-Fi provisioning state could not be read.");
        return err;
    }

    s_inited = true;

    if (provisioned) {
        network_prov_mgr_deinit();
        s_prov_initialized = false;

        taskENTER_CRITICAL(&s_lock);
        s_has_credentials = true;
        taskEXIT_CRITICAL(&s_lock);

        update_state(WIFI_MGR_STATE_CONNECTING, "Connecting to saved network...");
        err = esp_wifi_set_mode(WIFI_MODE_STA);
        if (err == ESP_OK) {
            err = esp_wifi_start();
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Could not start Wi-Fi station: %s", esp_err_to_name(err));
            update_state(WIFI_MGR_STATE_UNAVAILABLE, "Wi-Fi station failed to start.");
            return err;
        }
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Starting SoftAP provisioning as %s", s_service_name);
    err = start_provisioning_service();
    if (err != ESP_OK) {
        if (s_prov_initialized) {
            network_prov_mgr_deinit();
            s_prov_initialized = false;
        }
        return err;
    }

    return ESP_OK;
}
