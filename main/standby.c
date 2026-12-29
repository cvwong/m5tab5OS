#include "standby.h"

#include <stdbool.h>
#include <stdint.h>

#include "app_settings.h"
#include "bsp/esp-bsp.h"
#include "esp_err.h"
#include "esp_log.h"
#include "lvgl.h"

#define TAG "standby"

#define STANDBY_DEFAULT_SECONDS 60
#define STANDBY_DEFAULT_BRIGHTNESS 70
#define STANDBY_TICK_MS 250

static lv_obj_t *s_overlay;
static lv_indev_t *s_indev;
static uint32_t s_last_activity;
static uint16_t s_timeout_seconds = STANDBY_DEFAULT_SECONDS;
static uint8_t s_saved_brightness = STANDBY_DEFAULT_BRIGHTNESS;
static bool s_sleeping;
static bool s_initialized;

static uint16_t standby_validate_timeout(uint16_t seconds)
{
    if (seconds == 0 || seconds == 5 || seconds == 10 || seconds == 30 || seconds == 60) {
        return seconds;
    }
    return STANDBY_DEFAULT_SECONDS;
}

static void standby_wake(void)
{
    if (!s_sleeping) {
        return;
    }
    s_sleeping = false;
    s_last_activity = lv_tick_get();
    esp_err_t err = bsp_display_brightness_set(s_saved_brightness);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not restore brightness: %s", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "Woke from standby");
}

static void standby_sleep(void)
{
    if (s_sleeping || s_overlay == NULL) {
        return;
    }
    s_saved_brightness = app_settings_get_brightness(STANDBY_DEFAULT_BRIGHTNESS);
    s_sleeping = true;
    lv_obj_set_hidden(s_overlay, false);
    lv_obj_move_foreground(s_overlay);
    esp_err_t err = bsp_display_brightness_set(0);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not blank the backlight: %s", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "Entered standby after %u seconds", (unsigned)s_timeout_seconds);
}

static void standby_overlay_event(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESSED) {
        standby_wake();
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        if (!s_sleeping && s_overlay != NULL) {
            lv_obj_set_hidden(s_overlay, true);
        }
    }
}

static void standby_activity_event(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    s_last_activity = lv_tick_get();
    if (s_sleeping && code == LV_EVENT_PRESSED) {
        standby_wake();
    }
    if (!s_sleeping && s_overlay != NULL &&
        (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST)) {
        lv_obj_set_hidden(s_overlay, true);
    }
}

static void standby_tick(lv_timer_t *timer)
{
    (void)timer;
    if (s_sleeping) {
        if (s_overlay != NULL) {
            lv_obj_move_foreground(s_overlay);
        }
        return;
    }
    if (s_overlay != NULL &&
        (s_indev == NULL || lv_indev_get_state(s_indev) == LV_INDEV_STATE_RELEASED)) {
        lv_obj_set_hidden(s_overlay, true);
    }
    if (s_indev != NULL && lv_indev_get_state(s_indev) == LV_INDEV_STATE_PRESSED) {
        s_last_activity = lv_tick_get();
        return;
    }
    uint32_t timeout_ms = (uint32_t)s_timeout_seconds * 1000u;
    if (timeout_ms > 0 && lv_tick_elaps(s_last_activity) >= timeout_ms) {
        standby_sleep();
    }
}

void standby_init(void)
{
    if (s_initialized) {
        return;
    }
    s_initialized = true;
    s_timeout_seconds =
        standby_validate_timeout(app_settings_get_standby_timeout(STANDBY_DEFAULT_SECONDS));
    s_last_activity = lv_tick_get();

    s_indev = bsp_display_get_input_dev();
    if (s_indev != NULL) {
        lv_indev_add_event_cb(s_indev, standby_activity_event, LV_EVENT_ALL, NULL);
    } else {
        ESP_LOGW(TAG, "No touch input device; activity tracking is limited");
    }

    s_overlay = lv_obj_create(lv_layer_top());
    if (s_overlay != NULL) {
        lv_obj_remove_style_all(s_overlay);
        lv_obj_set_pos(s_overlay, 0, 0);
        lv_obj_set_size(s_overlay, LV_PCT(100), LV_PCT(100));
        lv_obj_set_style_bg_opa(s_overlay, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_border_width(s_overlay, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(s_overlay, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_all(s_overlay, 0, LV_PART_MAIN);
        lv_obj_set_scrollable(s_overlay, false);
        lv_obj_set_clickable(s_overlay, true);
        lv_obj_set_hidden(s_overlay, true);
        lv_obj_add_event_cb(s_overlay, standby_overlay_event, LV_EVENT_ALL, NULL);
    }

    lv_timer_t *timer = lv_timer_create(standby_tick, STANDBY_TICK_MS, NULL);
    if (timer == NULL) {
        ESP_LOGW(TAG, "Could not create the standby timer");
    }
    if (s_timeout_seconds == 0) {
        ESP_LOGI(TAG, "Standby disabled");
    } else {
        ESP_LOGI(TAG, "Standby timeout is %u seconds", (unsigned)s_timeout_seconds);
    }
}

void standby_set_timeout_seconds(uint16_t seconds)
{
    s_timeout_seconds = standby_validate_timeout(seconds);
}

uint16_t standby_get_timeout_seconds(void)
{
    return s_timeout_seconds;
}

bool standby_physical_activity(void)
{
    if (!s_initialized) {
        return false;
    }
    bool was_sleeping = s_sleeping;
    s_last_activity = lv_tick_get();
    if (s_sleeping) {
        standby_wake();
        if (s_overlay != NULL) {
            lv_obj_set_hidden(s_overlay, true);
        }
    }
    return was_sleeping;
}
