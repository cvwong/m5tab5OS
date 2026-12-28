#include "photo_viewer.h"

#include <dirent.h>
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

static uint8_t *s_pixels;
static lv_image_dsc_t s_descriptor;

static void photo_viewer_load_current(void);
static void photo_viewer_step(int delta);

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
        .rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_RGB,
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

static void photo_viewer_close_clicked(lv_event_t *event)
{
    (void)event;
    photo_viewer_close();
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
    ui_button_i18n(header, STR_CLOSE, 100, 40, UI_BUTTON_SECONDARY, photo_viewer_close_clicked,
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

    photo_viewer_create_overlay();
    if (s_overlay == NULL) {
        return false;
    }

    if (s_file_count == 0) {
        if (s_title != NULL) {
            ui_label_set_i18n(s_title, STR_CAMERA_PHOTOS);
        }
        if (s_count != NULL) {
            ui_label_set_text(s_count, "");
        }
        if (s_prev_button != NULL) {
            ui_button_set_enabled(s_prev_button, false);
        }
        if (s_next_button != NULL) {
            ui_button_set_enabled(s_next_button, false);
        }
        photo_viewer_show_message(storage_sd_mounted() ? STR_CAMERA_NO_PHOTOS : STR_CAMERA_NO_SD);
    } else {
        bool multiple = s_file_count > 1;
        if (s_prev_button != NULL) {
            ui_button_set_enabled(s_prev_button, multiple);
        }
        if (s_next_button != NULL) {
            ui_button_set_enabled(s_next_button, multiple);
        }
        photo_viewer_load_current();
    }
    return true;
}

void photo_viewer_close(void)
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
    s_file_count = 0;
    s_index = 0;
}

bool photo_viewer_is_open(void)
{
    return s_overlay != NULL;
}
