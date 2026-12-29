#include "app_settings.h"

#include <esp_log.h>
#include <nvs.h>

#define SETTINGS_NAMESPACE "tab5"
#define KEY_BRIGHTNESS "brightness"
#define KEY_STANDBY_TIMEOUT "standby_timeout"

static const char *TAG = "app_settings";

bool app_settings_get_u8(const char *key, uint8_t *value)
{
    nvs_handle_t nvs;
    if (nvs_open(SETTINGS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) {
        return false;
    }

    esp_err_t err = nvs_get_u8(nvs, key, value);
    nvs_close(nvs);
    return err == ESP_OK;
}

uint8_t app_settings_get_u8_or(const char *key, uint8_t fallback)
{
    uint8_t value;
    return app_settings_get_u8(key, &value) ? value : fallback;
}

void app_settings_set_u8(const char *key, uint8_t value)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not open settings: %s", esp_err_to_name(err));
        return;
    }

    err = nvs_set_u8(nvs, key, value);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not save '%s': %s", key, esp_err_to_name(err));
    }
    nvs_close(nvs);
}

bool app_settings_get_u32(const char *key, uint32_t *value)
{
    nvs_handle_t nvs;
    if (nvs_open(SETTINGS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) {
        return false;
    }

    esp_err_t err = nvs_get_u32(nvs, key, value);
    nvs_close(nvs);
    return err == ESP_OK;
}

uint32_t app_settings_get_u32_or(const char *key, uint32_t fallback)
{
    uint32_t value;
    return app_settings_get_u32(key, &value) ? value : fallback;
}

void app_settings_set_u32(const char *key, uint32_t value)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not open settings: %s", esp_err_to_name(err));
        return;
    }

    err = nvs_set_u32(nvs, key, value);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not save '%s': %s", key, esp_err_to_name(err));
    }
    nvs_close(nvs);
}

bool app_settings_get_string(const char *key, char *value, size_t size)
{
    if (value == NULL || size == 0) {
        return false;
    }
    nvs_handle_t nvs;
    if (nvs_open(SETTINGS_NAMESPACE, NVS_READONLY, &nvs) != ESP_OK) {
        return false;
    }
    size_t length = size;
    esp_err_t err = nvs_get_str(nvs, key, value, &length);
    nvs_close(nvs);
    return err == ESP_OK;
}

void app_settings_set_string(const char *key, const char *value)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(SETTINGS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not open settings: %s", esp_err_to_name(err));
        return;
    }
    err = nvs_set_str(nvs, key, value != NULL ? value : "");
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not save '%s': %s", key, esp_err_to_name(err));
    }
    nvs_close(nvs);
}

uint8_t app_settings_get_brightness(uint8_t default_percent)
{
    uint8_t value;
    if (!app_settings_get_u8(KEY_BRIGHTNESS, &value) || value < 5 || value > 100) {
        return default_percent;
    }
    return value;
}

void app_settings_set_brightness(uint8_t percent)
{
    app_settings_set_u8(KEY_BRIGHTNESS, percent);
}

uint8_t app_settings_get_standby_timeout(uint8_t default_seconds)
{
    uint8_t value;
    if (!app_settings_get_u8(KEY_STANDBY_TIMEOUT, &value) ||
        (value != 0 && value != 5 && value != 10 && value != 30 && value != 60)) {
        return default_seconds;
    }
    return value;
}

void app_settings_set_standby_timeout(uint8_t seconds)
{
    if (seconds != 0 && seconds != 5 && seconds != 10 && seconds != 30 && seconds != 60) {
        return;
    }
    app_settings_set_u8(KEY_STANDBY_TIMEOUT, seconds);
}
