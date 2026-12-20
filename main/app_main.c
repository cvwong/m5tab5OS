#include <stdlib.h>
#include <time.h>

#include "app_settings.h"
#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "nvs_flash.h"
#include "ota_manager.h"
#include "ui.h"
#include "wifi_manager.h"

#define DEFAULT_BRIGHTNESS 70

static const char *TAG = "tab5_starter";

static void init_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);
}

void app_main(void)
{
    ESP_LOGI(TAG, "Starting M5Stack Tab5 starter firmware");

    init_nvs();
    setenv("TZ", CONFIG_APP_TIMEZONE, 1);
    tzset();

    /* Power the C6 early so it can boot while the display is initialized. */
    esp_err_t err = bsp_feature_enable(BSP_FEATURE_WIFI, true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not enable Wi-Fi co-processor power: %s", esp_err_to_name(err));
    }

    lv_display_t *display = bsp_display_start();
    if (display == NULL) {
        ESP_LOGE(TAG, "Display initialization failed");
        esp_restart();
    }

    bsp_display_lock(0);
#if CONFIG_APP_DISPLAY_ROTATION_270
    bsp_display_rotate(display, LV_DISPLAY_ROTATION_270);
#else
    bsp_display_rotate(display, LV_DISPLAY_ROTATION_90);
#endif
    bsp_display_unlock();

    uint8_t brightness = app_settings_get_brightness(DEFAULT_BRIGHTNESS);

    if (ota_manager_init() != ESP_OK) {
        ESP_LOGW(TAG, "OTA manager initialization failed");
    }

    bsp_display_lock(0);
    ui_init(brightness);
    bsp_display_unlock();

    err = bsp_display_brightness_set(brightness);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not set initial brightness: %s", esp_err_to_name(err));
    }

    err = wifi_manager_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi initialization failed: %s", esp_err_to_name(err));
    }

    /* A freshly installed OTA image stays pending until it reaches this point. */
    err = esp_ota_mark_app_valid_cancel_rollback();
    if (err != ESP_OK) {
        ESP_LOGD(TAG, "No pending OTA image to validate (%s)", esp_err_to_name(err));
    }

    ESP_LOGI(TAG, "Startup complete");
}
