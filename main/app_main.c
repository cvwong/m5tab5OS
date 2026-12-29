#include <stdlib.h>
#include <time.h>

#include "alarm_service.h"
#include "app_settings.h"
#include "app_shell.h"
#include "audio_player.h"
#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "i18n.h"
#include "keyboard_service.h"
#include "nvs_flash.h"
#include "notes_storage.h"
#include "orientation.h"
#include "ota_manager.h"
#include "power_service.h"
#include "print_service.h"
#include "standby.h"
#include "storage.h"
#include "theme.h"
#include "time_service.h"
#include "ui_kit.h"
#include "usb_printer.h"
#include "wifi_manager.h"

#define DEFAULT_BRIGHTNESS 70

static const char *TAG = "m5tab5os";

static lv_display_t *start_display(void)
{
    bsp_display_cfg_t cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size = BSP_LCD_H_RES * CONFIG_BSP_LCD_DRAW_BUF_HEIGHT,
#if CONFIG_BSP_LCD_DRAW_BUF_DOUBLE
        .double_buffer = true,
#else
        .double_buffer = false,
#endif
        .flags = {
            .buff_dma = true,
            /* The P4 can DMA from PSRAM. Keeping the draw and rotation
             * buffers there leaves internal RAM for Wi-Fi, USB and tasks. */
            .buff_spiram = true,
            .sw_rotate = true,
        },
    };
    /* The editor, drawing export, and app callbacks run from the LVGL task. */
    cfg.lvgl_port_cfg.task_stack = 12288;
    return bsp_display_start_with_config(&cfg);
}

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
    ESP_LOGI(TAG, "Starting M5Tab5 OS %s", esp_app_get_description()->version);

    init_nvs();
    time_service_init_timezone();

    /* Power the C6 early so it can boot while the display is initialized. */
    esp_err_t err = bsp_feature_enable(BSP_FEATURE_WIFI, true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not enable Wi-Fi co-processor power: %s", esp_err_to_name(err));
    }

    lv_display_t *display = start_display();
    if (display == NULL) {
        ESP_LOGE(TAG, "Display initialization failed");
        esp_restart();
    }

    bsp_display_lock(0);
    orientation_init(display);
    bsp_display_unlock();

    time_service_init();
    power_service_init();

    uint8_t brightness = app_settings_get_brightness(DEFAULT_BRIGHTNESS);

    i18n_init();
    theme_init();
    alarm_service_init();
    storage_init();
    if (notes_storage_init() != ESP_OK) {
        ESP_LOGW(TAG, "Sticky-note storage unavailable");
    }
    if (!usb_printer_init()) {
        ESP_LOGW(TAG, "USB printer support initialization failed");
    }
    if (!print_service_init()) {
        ESP_LOGW(TAG, "Print service initialization failed");
    }
    if (!audio_player_init()) {
        ESP_LOGW(TAG, "Audio player initialization failed");
    }

    if (ota_manager_init() != ESP_OK) {
        ESP_LOGW(TAG, "OTA manager initialization failed");
    }

    if (keyboard_service_start() != ESP_OK) {
        ESP_LOGW(TAG, "Tab5 keyboard service unavailable");
    }

    bsp_display_lock(0);
    app_shell_init();
    standby_init();
    ui_keyboard_input_init();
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
