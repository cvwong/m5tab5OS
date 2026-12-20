#pragma once

#include <stdbool.h>
#include <esp_err.h>

typedef enum {
    OTA_MANAGER_STATE_IDLE = 0,
    OTA_MANAGER_STATE_RUNNING,
    OTA_MANAGER_STATE_SUCCESS,
    OTA_MANAGER_STATE_FAILED,
} ota_manager_state_t;

typedef struct {
    ota_manager_state_t state;
    int progress;
    char message[160];
} ota_manager_status_t;

esp_err_t ota_manager_init(void);
esp_err_t ota_manager_start(void);
void ota_manager_get_status(ota_manager_status_t *status);
bool ota_manager_url_configured(void);
