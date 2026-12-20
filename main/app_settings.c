#include "app_settings.h"

#include <esp_log.h>
#include <nvs.h>

#define SETTINGS_NAMESPACE "tab5"
#define KEY_BRIGHTNESS "brightness"

static const char *TAG = "app_settings";

uint8_t app_settings_get_brightness(uint8_t default_percent)
{
    nvs_handle_t nvs;
    if (nvs_open(SETTINGS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) {
        return default_percent;
    }

    uint8_t value = 0;
    esp_err_t err = nvs_get_u8(nvs, KEY_BRIGHTNESS, &value);
    nvs_close(nvs);

    if (err != ESP_OK || value < 5 || value > 100) {
        return default_percent;
    }
    return value;
}

void app_settings_set_brightness(uint8_t percent)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not open settings: %s", esp_err_to_name(err));
        return;
    }

    err = nvs_set_u8(nvs, KEY_BRIGHTNESS, percent);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not save brightness: %s", esp_err_to_name(err));
    }
    nvs_close(nvs);
}
