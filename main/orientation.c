#include "orientation.h"

#include <stdbool.h>
#include <stdint.h>

#include "app_settings.h"
#include "camera_service.h"
#include "esp_log.h"
#include "sdkconfig.h"

#define TAG "orientation"
#define SETTING_ORIENTATION "orientation"

#if CONFIG_APP_DISPLAY_ROTATION_270
#define ORIENTATION_DEFAULT_FLIPPED true
#else
#define ORIENTATION_DEFAULT_FLIPPED false
#endif

static lv_display_t *s_display;
static bool s_flipped;

static void orientation_apply_display(void)
{
    if (s_display == NULL) {
        return;
    }
    lv_display_set_rotation(s_display, s_flipped ? LV_DISPLAY_ROTATION_270
                                                 : LV_DISPLAY_ROTATION_90);
}

void orientation_init(lv_display_t *display)
{
    s_display = display != NULL ? display : lv_display_get_default();
    bool flipped = ORIENTATION_DEFAULT_FLIPPED;
    uint8_t stored = 0;
    if (app_settings_get_u8(SETTING_ORIENTATION, &stored) && stored <= 1) {
        flipped = stored != 0;
    }
    s_flipped = flipped;
    orientation_apply_display();
    camera_service_set_orientation_flipped(s_flipped);
    ESP_LOGI(TAG, "Interface orientation: %s", s_flipped ? "180 degrees" : "normal");
}

void orientation_set_flipped(bool flipped)
{
    if (s_flipped == flipped) {
        return;
    }
    s_flipped = flipped;
    orientation_apply_display();
    camera_service_set_orientation_flipped(s_flipped);
    app_settings_set_u8(SETTING_ORIENTATION, flipped ? 1 : 0);
    ESP_LOGI(TAG, "Interface orientation: %s", flipped ? "180 degrees" : "normal");
}

bool orientation_is_flipped(void)
{
    return s_flipped;
}
