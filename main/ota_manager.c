#include "ota_manager.h"

#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"
#include "wifi_manager.h"

#define OTA_TASK_STACK_SIZE 10240
#define OTA_TASK_PRIORITY 5
#define OTA_RESTART_DELAY_MS 2500
#define OTA_HTTP_BUFFER_SIZE 4096
#define OTA_HTTP_TIMEOUT_MS 30000

static const char *TAG = "ota_manager";

static SemaphoreHandle_t s_lock;
static ota_manager_status_t s_status = {
    .state = OTA_MANAGER_STATE_IDLE,
    .progress = 0,
    .message = "Idle",
};

static void set_status(ota_manager_state_t state, int progress, const char *message)
{
    if (s_lock == NULL) {
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.state = state;
    s_status.progress = progress;
    if (message != NULL) {
        snprintf(s_status.message, sizeof(s_status.message), "%s", message);
    }
    xSemaphoreGive(s_lock);
}

bool ota_manager_url_configured(void)
{
    return strlen(CONFIG_APP_OTA_URL) > 0;
}

void ota_manager_get_status(ota_manager_status_t *status)
{
    if (status == NULL) {
        return;
    }

    if (s_lock == NULL) {
        status->state = OTA_MANAGER_STATE_IDLE;
        status->progress = 0;
        snprintf(status->message, sizeof(status->message), "OTA is starting...");
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    *status = s_status;
    xSemaphoreGive(s_lock);
}

esp_err_t ota_manager_init(void)
{
    if (s_lock != NULL) {
        return ESP_OK;
    }

    s_lock = xSemaphoreCreateMutex();
    if (s_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }

    if (!ota_manager_url_configured()) {
        set_status(OTA_MANAGER_STATE_IDLE, 0,
                   "Set CONFIG_APP_OTA_URL in menuconfig to enable updates.");
    } else {
        set_status(OTA_MANAGER_STATE_IDLE, 0, "Ready to check for an update.");
    }
    return ESP_OK;
}

static void ota_task(void *arg)
{
    (void)arg;

    esp_http_client_config_t http_config = {
        .url = CONFIG_APP_OTA_URL,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = OTA_HTTP_TIMEOUT_MS,
        .keep_alive_enable = true,
        .buffer_size = OTA_HTTP_BUFFER_SIZE,
    };
    esp_https_ota_config_t ota_config = {
        .http_config = &http_config,
    };

    esp_https_ota_handle_t handle = NULL;
    set_status(OTA_MANAGER_STATE_RUNNING, 0, "Connecting to the update server...");

    esp_err_t err = esp_https_ota_begin(&ota_config, &handle);
    if (err != ESP_OK) {
        char message[sizeof(s_status.message)];
        snprintf(message, sizeof(message), "Could not start the update: %s", esp_err_to_name(err));
        ESP_LOGE(TAG, "%s", message);
        set_status(OTA_MANAGER_STATE_FAILED, 0, message);
        vTaskDelete(NULL);
        return;
    }

    esp_app_desc_t new_app_desc;
    if (esp_https_ota_get_img_desc(handle, &new_app_desc) == ESP_OK) {
        char message[sizeof(s_status.message)];
        snprintf(message, sizeof(message), "Downloading firmware %s...", new_app_desc.version);
        set_status(OTA_MANAGER_STATE_RUNNING, 0, message);
        ESP_LOGI(TAG, "Update image version: %s", new_app_desc.version);
    }

    const int image_size = esp_https_ota_get_image_size(handle);
    int last_progress = -1;

    while ((err = esp_https_ota_perform(handle)) == ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
        const size_t bytes_read = esp_https_ota_get_image_len_read(handle);
        int progress = 0;
        if (image_size > 0) {
            progress = (int)((bytes_read * 100) / (size_t)image_size);
            if (progress > 99) {
                progress = 99;
            }
        }

        if (progress != last_progress) {
            last_progress = progress;
            set_status(OTA_MANAGER_STATE_RUNNING, progress, "Downloading update...");
        }
        vTaskDelay(1);
    }

    if (err != ESP_OK) {
        char message[sizeof(s_status.message)];
        snprintf(message, sizeof(message), "Download failed: %s", esp_err_to_name(err));
        ESP_LOGE(TAG, "%s", message);
        set_status(OTA_MANAGER_STATE_FAILED, last_progress < 0 ? 0 : last_progress, message);
        esp_https_ota_abort(handle);
        vTaskDelete(NULL);
        return;
    }

    if (!esp_https_ota_is_complete_data_received(handle)) {
        set_status(OTA_MANAGER_STATE_FAILED, last_progress < 0 ? 0 : last_progress,
                   "The update download was incomplete.");
        esp_https_ota_abort(handle);
        vTaskDelete(NULL);
        return;
    }

    err = esp_https_ota_finish(handle);
    if (err != ESP_OK) {
        char message[sizeof(s_status.message)];
        snprintf(message, sizeof(message), "Firmware validation failed: %s", esp_err_to_name(err));
        ESP_LOGE(TAG, "%s", message);
        set_status(OTA_MANAGER_STATE_FAILED, last_progress < 0 ? 0 : last_progress, message);
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "Update installed, restarting");
    set_status(OTA_MANAGER_STATE_SUCCESS, 100, "Update installed. Restarting...");
    vTaskDelay(pdMS_TO_TICKS(OTA_RESTART_DELAY_MS));
    esp_restart();
    vTaskDelete(NULL);
}

esp_err_t ota_manager_start(void)
{
    if (s_lock == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!ota_manager_url_configured()) {
        set_status(OTA_MANAGER_STATE_FAILED, 0,
                   "Set CONFIG_APP_OTA_URL in menuconfig first.");
        return ESP_ERR_INVALID_ARG;
    }

    ota_manager_status_t status;
    ota_manager_get_status(&status);
    if (status.state == OTA_MANAGER_STATE_RUNNING || status.state == OTA_MANAGER_STATE_SUCCESS) {
        return ESP_ERR_INVALID_STATE;
    }

    if (!wifi_manager_is_connected()) {
        set_status(OTA_MANAGER_STATE_FAILED, 0, "Connect to Wi-Fi before checking for updates.");
        return ESP_ERR_INVALID_STATE;
    }

    set_status(OTA_MANAGER_STATE_RUNNING, 0, "Starting the update...");
    BaseType_t created = xTaskCreate(ota_task, "ota_update", OTA_TASK_STACK_SIZE, NULL,
                                     OTA_TASK_PRIORITY, NULL);
    if (created != pdPASS) {
        set_status(OTA_MANAGER_STATE_FAILED, 0, "Not enough memory to start the update.");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
