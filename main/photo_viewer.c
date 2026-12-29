#include "photo_viewer.h"

#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "driver/jpeg_decode.h"
#include "esp_err.h"
#include "esp_log.h"
#include "storage.h"
#include "theme.h"
#include "ui_kit.h"

#define TAG "photo_viewer"

#define PHOTO_VIEW_MAX_FILES 64
#define PHOTO_VIEW_NAME_MAX 128
#define PHOTO_VIEW_PATH_MAX 512
#define PHOTO_VIEW_AREA_W 1256
#define PHOTO_VIEW_AREA_H 644
#define PHOTO_VIEW_MAX_JPEG_FILE (24u * 1024u * 1024u)
#define PHOTO_VIEW_MAX_IMAGE_PIXELS 4000000u
#define PHOTO_VIEW_MAX_IMAGE_DIM 8192u

static char s_directory[PHOTO_VIEW_PATH_MAX];
static char s_files[PHOTO_VIEW_MAX_FILES][PHOTO_VIEW_NAME_MAX];
static size_t s_file_count;
static size_t s_index;

static lv_obj_t *s_overlay;
static lv_obj_t *s_title;
static lv_obj_t *s_count;
static lv_obj_t *s_area;
static lv_obj_t *s_message;
static lv_obj_t *s_image;
static lv_obj_t *s_prev_button;
static lv_obj_t *s_next_button;

static lv_obj_t *s_list_overlay;
static lv_obj_t *s_list_count;
static lv_obj_t *s_list_rows;

static lv_obj_t *s_delete_modal;
static lv_obj_t *s_delete_error;
static size_t s_delete_index;
static char s_delete_name[PHOTO_VIEW_NAME_MAX];

static uint8_t *s_pixels;
static lv_image_dsc_t s_descriptor;

static void photo_viewer_load_current(void);
static void photo_viewer_step(int delta);
static void photo_viewer_update_nav(void);
static void photo_viewer_close_viewer(void);
static void photo_viewer_open_for_index(size_t index);
static void photo_list_refresh(void);
static void photo_request_delete(size_t index);
static void photo_delete_modal_close(void);

static bool photo_is_jpeg(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot != NULL && (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0);
}

static int photo_compare_desc(const void *a, const void *b)
{
    return strcmp((const char *)b, (const char *)a);
}

static void photo_scan(void)
{
    s_file_count = 0;
    DIR *directory = opendir(s_directory);
    if (directory == NULL) {
        return;
    }

    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL && s_file_count < PHOTO_VIEW_MAX_FILES) {
        size_t name_length = strlen(entry->d_name);
        if (!photo_is_jpeg(entry->d_name) || name_length >= PHOTO_VIEW_NAME_MAX) {
            continue;
        }
        char path[PHOTO_VIEW_PATH_MAX];
        int length = snprintf(path, sizeof(path), "%s/%s", s_directory, entry->d_name);
        if (length < 0 || length >= (int)sizeof(path)) {
            continue;
        }
        struct stat info;
        if (stat(path, &info) != 0 || !S_ISREG(info.st_mode)) {
            continue;
        }
        memcpy(s_files[s_file_count], entry->d_name, name_length + 1);
        s_file_count++;
    }
    closedir(directory);
    qsort(s_files, s_file_count, sizeof(s_files[0]), photo_compare_desc);
}

static bool photo_decode_jpeg(const char *path, uint8_t **pixels_out, lv_image_dsc_t *descriptor)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return false;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return false;
    }
    long file_size = ftell(file);
    if (file_size <= 0 || (uint32_t)file_size > PHOTO_VIEW_MAX_JPEG_FILE) {
        fclose(file);
        return false;
    }
    if (fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return false;
    }

    jpeg_decode_memory_alloc_cfg_t input_cfg = {
        .buffer_direction = JPEG_DEC_ALLOC_INPUT_BUFFER,
    };
    size_t allocated_input = 0;
    uint8_t *input =
        (uint8_t *)jpeg_alloc_decoder_mem((size_t)file_size, &input_cfg, &allocated_input);
    if (input == NULL) {
        fclose(file);
        return false;
    }
    size_t read = fread(input, 1, (size_t)file_size, file);
    fclose(file);
    if (read != (size_t)file_size) {
        free(input);
        return false;
    }

    jpeg_decode_picture_info_t info;
    if (jpeg_decoder_get_info(input, (uint32_t)file_size, &info) != ESP_OK || info.width == 0 ||
        info.height == 0 || info.width > PHOTO_VIEW_MAX_IMAGE_DIM ||
        info.height > PHOTO_VIEW_MAX_IMAGE_DIM ||
        (uint64_t)info.width * info.height > PHOTO_VIEW_MAX_IMAGE_PIXELS) {
        free(input);
        return false;
    }

    uint32_t mcu_w = 16;
    uint32_t mcu_h = 16;
    if (info.sample_method == JPEG_DOWN_SAMPLING_YUV444 ||
        info.sample_method == JPEG_DOWN_SAMPLING_GRAY) {
        mcu_w = 8;
        mcu_h = 8;
    } else if (info.sample_method == JPEG_DOWN_SAMPLING_YUV422) {
        mcu_h = 8;
    }
    uint32_t padded_width = ((info.width + mcu_w - 1) / mcu_w) * mcu_w;
    uint32_t padded_height = ((info.height + mcu_h - 1) / mcu_h) * mcu_h;
    size_t output_bytes = (size_t)padded_width * padded_height * 2u;

    jpeg_decode_memory_alloc_cfg_t output_cfg = {
        .buffer_direction = JPEG_DEC_ALLOC_OUTPUT_BUFFER,
    };
    size_t allocated_output = 0;
    uint8_t *output =
        (uint8_t *)jpeg_alloc_decoder_mem(output_bytes, &output_cfg, &allocated_output);
    if (output == NULL) {
        free(input);
        return false;
    }

    jpeg_decoder_handle_t decoder = NULL;
    jpeg_decode_engine_cfg_t engine = {
        .timeout_ms = 2000,
    };
    if (jpeg_new_decoder_engine(&engine, &decoder) != ESP_OK) {
        free(input);
        free(output);
        return false;
    }
    jpeg_decode_cfg_t config = {
        .output_format = JPEG_DECODE_OUT_FORMAT_RGB565,
        .rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR,
        .conv_std = JPEG_YUV_RGB_CONV_STD_BT601,
    };
    uint32_t decoded_size = 0;
    esp_err_t err = jpeg_decoder_process(decoder, &config, input, (uint32_t)file_size, output,
                                         (uint32_t)allocated_output, &decoded_size);
    jpeg_del_decoder_engine(decoder);
    free(input);
    if (err != ESP_OK || decoded_size == 0) {
        free(output);
        return false;
    }

    memset(descriptor, 0, sizeof(*descriptor));
    descriptor->header.magic = LV_IMAGE_HEADER_MAGIC;
    descriptor->header.cf = LV_COLOR_FORMAT_RGB565;
    descriptor->header.w = info.width;
    descriptor->header.h = info.height;
    descriptor->header.stride = padded_width * 2;
    descriptor->data_size = decoded_size;
    descriptor->data = output;
    *pixels_out = output;
    (void)padded_height;
    return true;
}

static void photo_viewer_show_message(i18n_str_t text)
{
    if (s_image != NULL) {
        lv_obj_delete(s_image);
        s_image = NULL;
    }
    if (s_pixels != NULL) {
        free(s_pixels);
        s_pixels = NULL;
    }
    memset(&s_descriptor, 0, sizeof(s_descriptor));
    if (s_message != NULL) {
        ui_label_set_i18n(s_message, text);
        lv_obj_set_hidden(s_message, false);
    }
}

static void photo_viewer_back_clicked(lv_event_t *event)
{
    (void)event;
    photo_viewer_close_viewer();
}

static void photo_viewer_delete_clicked(lv_event_t *event)
{
    (void)event;
    photo_request_delete(s_index);
}

static void photo_viewer_prev_clicked(lv_event_t *event)
{
    (void)event;
    photo_viewer_step(-1);
}

static void photo_viewer_next_clicked(lv_event_t *event)
{
    (void)event;
    photo_viewer_step(1);
}

static void photo_viewer_create_overlay(void)
{
    s_overlay = lv_obj_create(lv_layer_top());
    if (s_overlay == NULL) {
        return;
    }
    lv_obj_remove_style_all(s_overlay);
    lv_obj_set_size(s_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_overlay, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_clickable(s_overlay, true);
    lv_obj_set_scrollable(s_overlay, false);
    lv_obj_set_flex_flow(s_overlay, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_overlay, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_overlay, 8, LV_PART_MAIN);

    lv_obj_t *header = lv_obj_create(s_overlay);
    lv_obj_remove_style_all(header);
    lv_obj_set_width(header, LV_PCT(100));
    lv_obj_set_height(header, 44);
    lv_obj_set_scrollable(header, false);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(header, 8, LV_PART_MAIN);

    s_prev_button = ui_button_i18n(header, STR_CAMERA_PREVIOUS, 110, 40, UI_BUTTON_SECONDARY,
                                   photo_viewer_prev_clicked, NULL);
    s_title = ui_label(header, "", 18, 0xFFFFFFFF);
    lv_obj_set_flex_grow(s_title, 1);
    lv_label_set_long_mode(s_title, LV_LABEL_LONG_DOT);
    s_count = ui_label(header, "", 16, 0xFFFFFFFF);
    lv_obj_set_width(s_count, 80);
    lv_obj_set_style_text_align(s_count, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    s_next_button = ui_button_i18n(header, STR_CAMERA_NEXT, 110, 40, UI_BUTTON_SECONDARY,
                                   photo_viewer_next_clicked, NULL);
    ui_button_i18n(header, STR_FILES_DELETE, 100, 40, UI_BUTTON_DANGER,
                   photo_viewer_delete_clicked, NULL);
    ui_button_i18n(header, STR_BACK, 100, 40, UI_BUTTON_SECONDARY, photo_viewer_back_clicked,
                   NULL);

    s_area = lv_obj_create(s_overlay);
    lv_obj_remove_style_all(s_area);
    lv_obj_set_width(s_area, LV_PCT(100));
    lv_obj_set_flex_grow(s_area, 1);
    lv_obj_set_scrollable(s_area, false);
    lv_obj_set_flex_flow(s_area, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_area, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(s_area, 0, LV_PART_MAIN);

    s_message = ui_label_i18n(s_area, STR_CAMERA_NO_PHOTOS, 20, 0xFFC0C0C0);
    lv_obj_set_hidden(s_message, true);
}

static void photo_viewer_step(int delta)
{
    if (s_file_count <= 1) {
        return;
    }
    if (delta > 0) {
        s_index = (s_index + 1) % s_file_count;
    } else {
        s_index = (s_index + s_file_count - 1) % s_file_count;
    }
    photo_viewer_load_current();
}

static void photo_viewer_load_current(void)
{
    if (s_file_count == 0 || s_index >= s_file_count) {
        return;
    }

    char path[PHOTO_VIEW_PATH_MAX];
    int length = snprintf(path, sizeof(path), "%s/%s", s_directory, s_files[s_index]);
    if (s_title != NULL) {
        ui_label_set_text(s_title, s_files[s_index]);
    }
    if (s_count != NULL) {
        char count[32];
        snprintf(count, sizeof(count), "%u / %u", (unsigned)(s_index + 1),
                 (unsigned)s_file_count);
        ui_label_set_text(s_count, count);
    }

    if (s_image != NULL) {
        lv_obj_delete(s_image);
        s_image = NULL;
    }
    if (s_pixels != NULL) {
        free(s_pixels);
        s_pixels = NULL;
    }
    memset(&s_descriptor, 0, sizeof(s_descriptor));

    uint8_t *pixels = NULL;
    lv_image_dsc_t descriptor;
    if (length < 0 || length >= (int)sizeof(path) ||
        !photo_decode_jpeg(path, &pixels, &descriptor)) {
        photo_viewer_show_message(STR_CAMERA_PHOTO_FAILED);
        ESP_LOGW(TAG, "Could not decode %s", path);
        return;
    }

    s_pixels = pixels;
    s_descriptor = descriptor;
    s_image = lv_image_create(s_area);
    lv_obj_set_clickable(s_image, false);
    lv_image_set_src(s_image, &s_descriptor);

    uint32_t width = s_descriptor.header.w;
    uint32_t height = s_descriptor.header.h;
    uint32_t zoom = 256;
    if (width > PHOTO_VIEW_AREA_W || height > PHOTO_VIEW_AREA_H) {
        uint32_t width_zoom = (uint32_t)(((uint64_t)PHOTO_VIEW_AREA_W * 256u) / width);
        uint32_t height_zoom = (uint32_t)(((uint64_t)PHOTO_VIEW_AREA_H * 256u) / height);
        zoom = width_zoom < height_zoom ? width_zoom : height_zoom;
        if (zoom < 16) {
            zoom = 16;
        }
    }
    lv_obj_set_size(s_image, (int32_t)(((uint64_t)width * zoom) / 256u),
                    (int32_t)(((uint64_t)height * zoom) / 256u));
    lv_image_set_scale(s_image, zoom);
    lv_image_set_antialias(s_image, true);
    lv_obj_set_hidden(s_image, false);
    if (s_message != NULL) {
        lv_obj_set_hidden(s_message, true);
    }
}

static void photo_viewer_update_nav(void)
{
    bool multiple = s_file_count > 1;
    if (s_prev_button != NULL) {
        ui_button_set_enabled(s_prev_button, multiple);
    }
    if (s_next_button != NULL) {
        ui_button_set_enabled(s_next_button, multiple);
    }
}

static void photo_viewer_close_viewer(void)
{
    if (s_overlay != NULL) {
        lv_obj_delete(s_overlay);
        s_overlay = NULL;
    }
    s_title = NULL;
    s_count = NULL;
    s_area = NULL;
    s_message = NULL;
    s_image = NULL;
    s_prev_button = NULL;
    s_next_button = NULL;
    if (s_pixels != NULL) {
        free(s_pixels);
        s_pixels = NULL;
    }
    memset(&s_descriptor, 0, sizeof(s_descriptor));
}

static void photo_viewer_open_for_index(size_t index)
{
    if (index >= s_file_count) {
        return;
    }
    s_index = index;
    if (s_overlay == NULL) {
        photo_viewer_create_overlay();
    }
    if (s_overlay == NULL) {
        return;
    }
    photo_viewer_update_nav();
    photo_viewer_load_current();
}

static void photo_delete_modal_close(void)
{
    if (s_delete_modal != NULL) {
        lv_obj_delete(s_delete_modal);
        s_delete_modal = NULL;
    }
    s_delete_error = NULL;
}

static void photo_delete_cancel_clicked(lv_event_t *event)
{
    (void)event;
    photo_delete_modal_close();
}

static void photo_delete_confirm_clicked(lv_event_t *event)
{
    (void)event;
    char path[PHOTO_VIEW_PATH_MAX];
    int length = snprintf(path, sizeof(path), "%s/%s", s_directory, s_delete_name);
    bool ok = length > 0 && length < (int)sizeof(path);
    if (ok && remove(path) != 0 && errno != ENOENT) {
        ok = false;
    }
    if (!ok) {
        if (s_delete_error != NULL) {
            ui_label_set_i18n(s_delete_error, STR_CAMERA_DELETE_FAILED);
            lv_obj_set_hidden(s_delete_error, false);
        }
        return;
    }

    bool viewer_open = s_overlay != NULL;
    size_t next_index = s_index;
    if (s_delete_index < next_index) {
        next_index--;
    }
    photo_delete_modal_close();
    photo_scan();
    if (viewer_open) {
        if (s_file_count == 0) {
            photo_viewer_close_viewer();
        } else {
            if (next_index >= s_file_count) {
                next_index = s_file_count - 1;
            }
            s_index = next_index;
            photo_viewer_update_nav();
            photo_viewer_load_current();
        }
    }
    photo_list_refresh();
}

static void photo_request_delete(size_t index)
{
    if (index >= s_file_count) {
        return;
    }
    photo_delete_modal_close();
    s_delete_index = index;
    memcpy(s_delete_name, s_files[index], sizeof(s_delete_name));

    const theme_palette_t *theme = theme_palette();
    s_delete_modal = ui_overlay_create(lv_layer_top());
    if (s_delete_modal == NULL) {
        return;
    }
    lv_obj_t *panel = ui_modal_panel(s_delete_modal, 560, 280);
    lv_obj_t *title = ui_label_i18n(panel, STR_FILES_DELETE, 20, theme->text);
    lv_obj_set_pos(title, 30, 24);
    lv_obj_t *name = ui_label(panel, s_delete_name, 16, theme->text);
    lv_obj_set_width(name, 500);
    lv_obj_set_pos(name, 30, 66);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    lv_obj_t *confirm = ui_label_i18n(panel, STR_CAMERA_DELETE_CONFIRM, 16, theme->muted);
    lv_obj_set_pos(confirm, 30, 100);
    s_delete_error = ui_label(panel, "", 14, theme->danger);
    lv_obj_set_pos(s_delete_error, 30, 140);
    lv_obj_set_hidden(s_delete_error, true);
    lv_obj_t *cancel = ui_button_i18n(panel, STR_FILES_CANCEL, 160, 48,
                                      UI_BUTTON_SECONDARY, photo_delete_cancel_clicked, NULL);
    lv_obj_set_pos(cancel, 170, 200);
    lv_obj_t *remove_button = ui_button_i18n(panel, STR_FILES_DELETE, 170, 48,
                                             UI_BUTTON_DANGER, photo_delete_confirm_clicked,
                                             NULL);
    lv_obj_set_pos(remove_button, 350, 200);
}

static void photo_list_row_clicked(lv_event_t *event)
{
    size_t index = (size_t)(intptr_t)lv_event_get_user_data(event);
    photo_viewer_open_for_index(index);
}

static void photo_list_delete_clicked(lv_event_t *event)
{
    size_t index = (size_t)(intptr_t)lv_event_get_user_data(event);
    photo_request_delete(index);
}

static void photo_list_close_clicked(lv_event_t *event)
{
    (void)event;
    photo_viewer_close();
}

static void photo_list_refresh(void)
{
    if (s_list_overlay == NULL || s_list_rows == NULL) {
        return;
    }
    lv_obj_clean(s_list_rows);
    if (s_list_count != NULL) {
        char count[32];
        if (storage_sd_mounted()) {
            snprintf(count, sizeof(count), "%u", (unsigned)s_file_count);
        } else {
            count[0] = '\0';
        }
        ui_label_set_text(s_list_count, count);
    }

    if (!storage_sd_mounted()) {
        lv_obj_t *message = ui_label_i18n(s_list_rows, STR_CAMERA_NO_SD, 18, 0xFFC0C0C0);
        lv_obj_set_width(message, LV_PCT(100));
        lv_obj_set_style_text_align(message, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_margin_top(message, 80, LV_PART_MAIN);
        return;
    }
    if (s_file_count == 0) {
        lv_obj_t *message =
            ui_label_i18n(s_list_rows, STR_CAMERA_NO_PHOTOS, 18, 0xFFC0C0C0);
        lv_obj_set_width(message, LV_PCT(100));
        lv_obj_set_style_text_align(message, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_margin_top(message, 80, LV_PART_MAIN);
        return;
    }

    const theme_palette_t *theme = theme_palette();
    for (size_t i = 0; i < s_file_count; ++i) {
        lv_obj_t *row = lv_obj_create(s_list_rows);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), 56);
        lv_obj_set_style_bg_color(row, lv_color_hex(theme->panel), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_hex(theme->border), LV_PART_MAIN);
        lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
        lv_obj_set_style_radius(row, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(row, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(row, 0, LV_PART_MAIN);
        lv_obj_set_scrollable(row, false);
        lv_obj_set_clickable(row, true);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 10, LV_PART_MAIN);
        lv_obj_add_event_cb(row, photo_list_row_clicked, LV_EVENT_CLICKED,
                            (void *)(intptr_t)i);

        lv_obj_t *name = ui_label(row, s_files[i], 16, theme->text);
        lv_obj_set_flex_grow(name, 1);
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);

        ui_button_i18n(row, STR_FILES_DELETE, 120, 44, UI_BUTTON_DANGER,
                       photo_list_delete_clicked, (void *)(intptr_t)i);
    }
}

static void photo_list_create_overlay(void)
{
    s_list_overlay = lv_obj_create(lv_layer_top());
    if (s_list_overlay == NULL) {
        return;
    }
    lv_obj_remove_style_all(s_list_overlay);
    lv_obj_set_size(s_list_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_list_overlay, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_list_overlay, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_clickable(s_list_overlay, true);
    lv_obj_set_scrollable(s_list_overlay, false);
    lv_obj_set_flex_flow(s_list_overlay, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_list_overlay, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_list_overlay, 8, LV_PART_MAIN);

    lv_obj_t *header = lv_obj_create(s_list_overlay);
    lv_obj_remove_style_all(header);
    lv_obj_set_width(header, LV_PCT(100));
    lv_obj_set_height(header, 44);
    lv_obj_set_scrollable(header, false);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(header, 8, LV_PART_MAIN);

    lv_obj_t *title = ui_label_i18n(header, STR_CAMERA_PHOTOS, 20, 0xFFFFFFFF);
    lv_obj_set_flex_grow(title, 1);
    s_list_count = ui_label(header, "", 16, 0xFFFFFFFF);
    lv_obj_set_width(s_list_count, 100);
    lv_obj_set_style_text_align(s_list_count, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    ui_button_i18n(header, STR_CLOSE, 100, 40, UI_BUTTON_SECONDARY, photo_list_close_clicked,
                   NULL);

    s_list_rows = lv_obj_create(s_list_overlay);
    lv_obj_remove_style_all(s_list_rows);
    lv_obj_set_width(s_list_rows, LV_PCT(100));
    lv_obj_set_flex_grow(s_list_rows, 1);
    lv_obj_set_scrollable(s_list_rows, true);
    lv_obj_set_flex_flow(s_list_rows, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_list_rows, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_list_rows, 6, LV_PART_MAIN);

    photo_list_refresh();
}

bool photo_viewer_open(const char *directory)
{
    photo_viewer_close();
    if (directory == NULL || directory[0] == '\0') {
        return false;
    }
    snprintf(s_directory, sizeof(s_directory), "%s", directory);
    s_file_count = 0;
    s_index = 0;
    if (storage_sd_mounted()) {
        photo_scan();
    }
    photo_list_create_overlay();
    return s_list_overlay != NULL;
}

void photo_viewer_close(void)
{
    photo_delete_modal_close();
    photo_viewer_close_viewer();
    if (s_list_overlay != NULL) {
        lv_obj_delete(s_list_overlay);
        s_list_overlay = NULL;
    }
    s_list_count = NULL;
    s_list_rows = NULL;
    s_file_count = 0;
    s_index = 0;
}

bool photo_viewer_is_open(void)
{
    return s_overlay != NULL || s_list_overlay != NULL;
}
