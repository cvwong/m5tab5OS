#include "app_camera.h"

#include <stdbool.h>
#include <stdio.h>

#include "camera_service.h"
#include "esp_err.h"
#include "esp_log.h"
#include "photo_viewer.h"
#include "storage.h"
#include "theme.h"
#include "ui_kit.h"

#define TAG "app_camera"

static lv_obj_t *s_preview;
static lv_obj_t *s_placeholder;
static lv_obj_t *s_preview_image;
static lv_image_dsc_t s_preview_descriptor;
static lv_obj_t *s_status;
static lv_obj_t *s_capture_button;
static lv_obj_t *s_photos_button;
static lv_timer_t *s_timer;
static bool s_first_frame;
static bool s_failed_shown;
static bool s_sd_mounted_last;
static bool s_capture_enabled_last;
static bool s_viewer_open_last;

static void status_set_text(const char *text, uint32_t color)
{
    if (s_status == NULL) {
        return;
    }
    ui_label_set_text(s_status, text);
    lv_obj_set_style_text_color(s_status, lv_color_hex(color), LV_PART_MAIN);
}

static void status_set_i18n(i18n_str_t text, uint32_t color)
{
    if (s_status == NULL) {
        return;
    }
    ui_label_set_i18n(s_status, text);
    lv_obj_set_style_text_color(s_status, lv_color_hex(color), LV_PART_MAIN);
}

static void show_base_status(void)
{
    const theme_palette_t *theme = theme_palette();
    if (storage_sd_mounted()) {
        status_set_text("", theme->muted);
    } else {
        status_set_i18n(STR_CAMERA_NO_SD, theme->warning);
    }
}

static void capture_clicked(lv_event_t *event)
{
    (void)event;
    const theme_palette_t *theme = theme_palette();
    if (!storage_sd_mounted()) {
        status_set_i18n(STR_CAMERA_NO_SD, theme->warning);
        return;
    }
    if (!camera_service_capture()) {
        return;
    }
    status_set_i18n(STR_CAMERA_SAVING, theme->text);
    if (s_capture_button != NULL) {
        ui_button_set_enabled(s_capture_button, false);
    }
    s_capture_enabled_last = false;
}

static void photos_clicked(lv_event_t *event)
{
    (void)event;
    const theme_palette_t *theme = theme_palette();
    if (camera_service_capture_busy()) {
        status_set_i18n(STR_CAMERA_SAVING, theme->text);
        return;
    }
    photo_viewer_open(CAMERA_PHOTO_DIR);
}

static void show_camera_failed(void)
{
    if (s_failed_shown) {
        return;
    }
    s_failed_shown = true;
    const theme_palette_t *theme = theme_palette();
    if (s_preview_image != NULL) {
        lv_obj_delete(s_preview_image);
        s_preview_image = NULL;
    }
    if (s_placeholder != NULL) {
        ui_label_set_i18n(s_placeholder, STR_CAMERA_UNAVAILABLE);
        lv_obj_set_style_text_color(s_placeholder, lv_color_hex(theme->danger), LV_PART_MAIN);
        lv_obj_set_hidden(s_placeholder, false);
    }
    status_set_i18n(STR_CAMERA_UNAVAILABLE, theme->danger);
    if (s_capture_button != NULL) {
        ui_button_set_enabled(s_capture_button, false);
    }
    s_capture_enabled_last = false;
}

static void camera_tick(lv_timer_t *timer)
{
    (void)timer;
    bool viewer_open = photo_viewer_is_open();
    if (viewer_open != s_viewer_open_last) {
        s_viewer_open_last = viewer_open;
        camera_service_set_preview_paused(viewer_open);
    }
    if (viewer_open) {
        return;
    }
    const theme_palette_t *theme = theme_palette();
    camera_service_state_t state = camera_service_state();

    if (state != CAMERA_SERVICE_STATE_STARTING && state != CAMERA_SERVICE_STATE_RUNNING) {
        show_camera_failed();
        return;
    }

    if (state == CAMERA_SERVICE_STATE_RUNNING) {
        const uint8_t *pixels = NULL;
        uint32_t sequence = 0;
        if (camera_service_preview_acquire(&pixels, &sequence)) {
            if (pixels != NULL) {
                int32_t preview_width = lv_obj_get_content_width(s_preview);
                int32_t preview_height = lv_obj_get_content_height(s_preview);
                uint32_t visible_width =
                    preview_width > 0 ? (uint32_t)preview_width : CAMERA_PREVIEW_WIDTH;
                uint32_t visible_height =
                    preview_height > 0 ? (uint32_t)preview_height : CAMERA_PREVIEW_HEIGHT;
                if (visible_width > CAMERA_PREVIEW_WIDTH) {
                    visible_width = CAMERA_PREVIEW_WIDTH;
                }
                if (visible_height > CAMERA_PREVIEW_HEIGHT) {
                    visible_height = CAMERA_PREVIEW_HEIGHT;
                }
                if (visible_width == 0) {
                    visible_width = 1;
                }
                if (visible_height == 0) {
                    visible_height = 1;
                }
                uint32_t offset_x = (CAMERA_PREVIEW_WIDTH - visible_width) / 2u;
                uint32_t offset_y = (CAMERA_PREVIEW_HEIGHT - visible_height) / 2u;

                if (s_preview_image == NULL) {
                    s_preview_image = lv_image_create(s_preview);
                    lv_obj_set_style_radius(s_preview_image, 0, LV_PART_MAIN);
                    /* Keep the controls bar above the live preview. */
                    lv_obj_move_to_index(s_preview_image, 0);
                    if (s_placeholder != NULL) {
                        lv_obj_set_hidden(s_placeholder, true);
                    }
                }
                memset(&s_preview_descriptor, 0, sizeof(s_preview_descriptor));
                s_preview_descriptor.header.magic = LV_IMAGE_HEADER_MAGIC;
                s_preview_descriptor.header.cf = LV_COLOR_FORMAT_RGB565;
                s_preview_descriptor.header.w = visible_width;
                s_preview_descriptor.header.h = visible_height;
                s_preview_descriptor.header.stride = CAMERA_PREVIEW_WIDTH * 2u;
                s_preview_descriptor.data_size =
                    (uint32_t)CAMERA_PREVIEW_WIDTH * CAMERA_PREVIEW_HEIGHT * 2u;
                s_preview_descriptor.data =
                    (uint8_t *)pixels +
                    (size_t)offset_y * CAMERA_PREVIEW_WIDTH * 2u + (size_t)offset_x * 2u;
                lv_obj_set_size(s_preview_image, (int32_t)visible_width,
                                (int32_t)visible_height);
                lv_image_set_src(s_preview_image, &s_preview_descriptor);
                lv_obj_center(s_preview_image);
                lv_obj_invalidate(s_preview_image);
            }
            (void)sequence;
            camera_service_preview_commit();
            if (!s_first_frame) {
                s_first_frame = true;
                show_base_status();
            }
        }

        bool sd_now = storage_sd_mounted();
        if (sd_now != s_sd_mounted_last) {
            s_sd_mounted_last = sd_now;
            if (s_first_frame) {
                show_base_status();
            }
        }

        bool ok = false;
        char name[128];
        if (camera_service_take_capture_result(&ok, name, sizeof(name))) {
            if (ok) {
                char text[160];
                snprintf(text, sizeof(text), "%s%s", i18n(STR_CAMERA_SAVED), name);
                status_set_text(text, theme->success);
            } else {
                status_set_i18n(STR_CAMERA_SAVE_FAILED, theme->danger);
            }
        }
    }

    bool enabled = state == CAMERA_SERVICE_STATE_RUNNING && storage_sd_mounted() &&
                   !camera_service_capture_busy();
    if (enabled != s_capture_enabled_last) {
        s_capture_enabled_last = enabled;
        if (s_capture_button != NULL) {
            ui_button_set_enabled(s_capture_button, enabled);
        }
    }
}

lv_obj_t *app_camera_create(lv_obj_t *parent)
{
    const theme_palette_t *theme = theme_palette();
    s_preview = NULL;
    s_placeholder = NULL;
    s_preview_image = NULL;
    s_status = NULL;
    s_capture_button = NULL;
    s_photos_button = NULL;
    s_timer = NULL;
    s_first_frame = false;
    s_failed_shown = false;
    s_sd_mounted_last = storage_sd_mounted();
    s_capture_enabled_last = false;

    lv_obj_t *root = lv_obj_create(parent);
    ui_apply_screen(root);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_scrollable(root, false);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(root, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_color(root, lv_color_hex(theme->bg), LV_PART_MAIN);

    s_preview = lv_obj_create(root);
    lv_obj_remove_style_all(s_preview);
    lv_obj_set_size(s_preview, LV_PCT(100), LV_PCT(100));
    lv_obj_set_scrollable(s_preview, false);
    lv_obj_set_style_bg_color(s_preview, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_preview, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_preview, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_preview, 0, LV_PART_MAIN);

    s_placeholder = ui_label_i18n(s_preview, STR_CAMERA_OPENING, 24, theme->muted);
    lv_obj_center(s_placeholder);

    lv_obj_t *controls = lv_obj_create(s_preview);
    lv_obj_remove_style_all(controls);
    lv_obj_set_width(controls, LV_PCT(100));
    lv_obj_set_height(controls, 56);
    lv_obj_align(controls, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_scrollable(controls, false);
    lv_obj_set_style_bg_color(controls, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(controls, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(controls, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(controls, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(controls, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(controls, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(controls, 12, LV_PART_MAIN);

    s_capture_button = ui_button_i18n(controls, STR_CAMERA_TAKE_PHOTO, 220, 56,
                                      UI_BUTTON_PRIMARY, capture_clicked, NULL);
    s_photos_button = ui_button_i18n(controls, STR_CAMERA_PHOTOS, 170, 56,
                                     UI_BUTTON_SECONDARY, photos_clicked, NULL);
    s_status = ui_label(controls, "", 18, theme->muted);
    lv_obj_set_flex_grow(s_status, 1);
    lv_obj_set_height(s_status, LV_SIZE_CONTENT);
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_status, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    ui_label_set_i18n(s_status, STR_CAMERA_OPENING);

    ui_button_set_enabled(s_capture_button, false);

    esp_err_t err = camera_service_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not start the camera service: %s", esp_err_to_name(err));
    }

    s_timer = lv_timer_create(camera_tick, 33, NULL);
    if (s_timer == NULL) {
        ESP_LOGE(TAG, "Could not create the camera preview timer");
    }
    return root;
}

void app_camera_close(void)
{
    if (s_timer != NULL) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    photo_viewer_close();
    s_viewer_open_last = false;
    if (s_preview_image != NULL) {
        lv_obj_delete(s_preview_image);
        s_preview_image = NULL;
    }
    camera_service_stop();
    s_preview = NULL;
    s_placeholder = NULL;
    s_status = NULL;
    s_capture_button = NULL;
    s_photos_button = NULL;
    s_first_frame = false;
    s_failed_shown = false;
    s_capture_enabled_last = false;
}
