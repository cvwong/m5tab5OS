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

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "driver/jpeg_decode.h"
#include "driver/ppa.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_private/esp_cache_private.h"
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
#define PHOTO_CACHE_SLOTS 4
#define PHOTO_PREFETCH_TASK_STACK (8 * 1024)
#define PHOTO_PREFETCH_TASK_PRIORITY 2
#define PHOTO_PREFETCH_TASK_CORE 1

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

typedef struct {
    bool used;
    char name[PHOTO_VIEW_NAME_MAX];
    uint8_t *pixels;
    lv_image_dsc_t descriptor;
    uint32_t stamp;
} photo_cache_slot_t;

typedef struct {
    char name[PHOTO_VIEW_NAME_MAX];
    char path[PHOTO_VIEW_PATH_MAX];
} photo_prefetch_request_t;

static ppa_client_handle_t s_ppa_clients[2];
static bool s_ppa_checked[2];
static size_t s_display_alignment;
static int64_t s_last_read_us;
static int64_t s_last_decode_us;

static photo_cache_slot_t s_cache[PHOTO_CACHE_SLOTS];
static SemaphoreHandle_t s_cache_lock;
static SemaphoreHandle_t s_load_lock;
static SemaphoreHandle_t s_prefetch_wake;
static TaskHandle_t s_prefetch_task;
static uint32_t s_cache_stamp;
static uint32_t s_cache_generation;
static int s_prefetch_count;
static photo_prefetch_request_t s_prefetch[2];
static bool s_displayed_valid;
static char s_displayed_name[PHOTO_VIEW_NAME_MAX];

/* Source ranges for each destination column/row, rebuilt once per image. */
static uint16_t s_scale_x0[PHOTO_VIEW_AREA_W];
static uint16_t s_scale_x1[PHOTO_VIEW_AREA_W];
static uint16_t s_scale_y0[PHOTO_VIEW_AREA_H];
static uint16_t s_scale_y1[PHOTO_VIEW_AREA_H];

static void photo_viewer_load_current(void);
static void photo_viewer_step(int delta);
static void photo_viewer_update_nav(void);
static void photo_viewer_close_viewer(void);
static void photo_viewer_open_for_index(size_t index);
static void photo_list_refresh(void);
static void photo_request_delete(size_t index);
static void photo_delete_modal_close(void);
static void photo_cache_cancel_prefetch(void);
static bool photo_prefetch_init(void);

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
    photo_cache_cancel_prefetch();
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
    int64_t decode_start = esp_timer_get_time();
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
    int64_t decode_read_done = esp_timer_get_time();
    s_last_read_us = decode_read_done - decode_start;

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
    s_last_decode_us = esp_timer_get_time() - decode_read_done;
    return true;
}

static size_t photo_display_alignment(void)
{
    if (s_display_alignment == 0) {
        size_t alignment = 0;
        if (esp_cache_get_alignment(MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA, &alignment) != ESP_OK ||
            alignment == 0) {
            alignment = 64;
        }
        s_display_alignment = alignment;
    }
    return s_display_alignment;
}

static bool photo_ppa_ready(int index)
{
    if (index < 0 || index > 1) {
        return false;
    }
    if (!s_ppa_checked[index]) {
        s_ppa_checked[index] = true;
        ppa_client_config_t config = {
            .oper_type = PPA_OPERATION_SRM,
        };
        if (ppa_register_client(&config, &s_ppa_clients[index]) != ESP_OK) {
            s_ppa_clients[index] = NULL;
            ESP_LOGW(TAG, "PPA photo scaling is unavailable");
        }
    }
    return s_ppa_clients[index] != NULL;
}

static uint8_t *photo_alloc_display(size_t bytes, size_t *allocated_out)
{
    size_t alignment = photo_display_alignment();
    size_t size = (bytes + alignment - 1u) & ~(alignment - 1u);
    void *pointer = heap_caps_aligned_alloc(alignment, size, MALLOC_CAP_SPIRAM);
    if (pointer != NULL) {
        *allocated_out = size;
    }
    return (uint8_t *)pointer;
}

/*
 * Choose the centred region of the source that has the display area's aspect
 * ratio, so the photo can fill the viewer without black margins.
 */
static void photo_cover_crop(uint32_t width, uint32_t height, uint32_t *crop_x_out,
                             uint32_t *crop_y_out, uint32_t *crop_w_out,
                             uint32_t *crop_h_out)
{
    uint32_t crop_x = 0;
    uint32_t crop_y = 0;
    uint32_t crop_w = width;
    uint32_t crop_h = height;
    uint64_t source_scaled = (uint64_t)width * PHOTO_VIEW_AREA_H;
    uint64_t target_scaled = (uint64_t)PHOTO_VIEW_AREA_W * height;
    if (source_scaled > target_scaled) {
        crop_w = (uint32_t)(((uint64_t)height * PHOTO_VIEW_AREA_W) / PHOTO_VIEW_AREA_H);
        if (crop_w == 0) {
            crop_w = 1;
        }
        if (crop_w > width) {
            crop_w = width;
        }
        crop_x = (width - crop_w) / 2u;
    } else if (source_scaled < target_scaled) {
        crop_h = (uint32_t)(((uint64_t)width * PHOTO_VIEW_AREA_H) / PHOTO_VIEW_AREA_W);
        if (crop_h == 0) {
            crop_h = 1;
        }
        if (crop_h > height) {
            crop_h = height;
        }
        crop_y = (height - crop_h) / 2u;
    }
    *crop_x_out = crop_x;
    *crop_y_out = crop_y;
    *crop_w_out = crop_w;
    *crop_h_out = crop_h;
}

static bool photo_scale_ppa(int ppa_index, const uint8_t *source, uint32_t source_width,
                            uint32_t source_height, uint32_t crop_x, uint32_t crop_y,
                            uint32_t crop_w, uint32_t crop_h, uint8_t *destination,
                            size_t destination_size)
{
    if (!photo_ppa_ready(ppa_index) || source_width == 0 ||
        source_height < crop_y + crop_h ||
        crop_x + crop_w > source_width || crop_w == 0 || crop_h == 0) {
        return false;
    }
    ppa_srm_oper_config_t config = {
        .in =
            {
                .buffer = (void *)source,
                .pic_w = source_width,
                .pic_h = source_height,
                .block_w = crop_w,
                .block_h = crop_h,
                .block_offset_x = crop_x,
                .block_offset_y = crop_y,
                .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
                .yuv_range = PPA_COLOR_RANGE_FULL,
                .yuv_std = PPA_COLOR_CONV_STD_RGB_YUV_BT601,
            },
        .out =
            {
                .buffer = destination,
                .buffer_size = (uint32_t)destination_size,
                .pic_w = PHOTO_VIEW_AREA_W,
                .pic_h = PHOTO_VIEW_AREA_H,
                .block_offset_x = 0,
                .block_offset_y = 0,
                .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
                .yuv_range = PPA_COLOR_RANGE_FULL,
                .yuv_std = PPA_COLOR_CONV_STD_RGB_YUV_BT601,
            },
        .rotation_angle = PPA_SRM_ROTATION_ANGLE_0,
        .scale_x = (float)PHOTO_VIEW_AREA_W / (float)crop_w,
        .scale_y = (float)PHOTO_VIEW_AREA_H / (float)crop_h,
        .mirror_x = false,
        .mirror_y = false,
        .rgb_swap = false,
        .byte_swap = false,
        .alpha_update_mode = PPA_ALPHA_NO_CHANGE,
        .alpha_fix_val = 0,
        .mode = PPA_TRANS_MODE_BLOCKING,
        .user_data = NULL,
    };
    esp_err_t err = ppa_do_scale_rotate_mirror(s_ppa_clients[ppa_index], &config);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "PPA photo scale failed: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

static void photo_prepare_scale(uint32_t source_x, uint32_t source_y, uint32_t source_width,
                                uint32_t source_height, uint32_t width, uint32_t height)
{
    for (uint32_t x = 0; x < width; ++x) {
        uint32_t start =
            source_x + (uint32_t)(((uint64_t)x * source_width) / width);
        uint32_t end = source_x + (uint32_t)(((uint64_t)(x + 1) * source_width + width - 1) /
                                             width);
        if (end <= start) {
            end = start + 1;
        }
        if (end > source_x + source_width) {
            end = source_x + source_width;
        }
        s_scale_x0[x] = (uint16_t)start;
        s_scale_x1[x] = (uint16_t)end;
    }
    for (uint32_t y = 0; y < height; ++y) {
        uint32_t start =
            source_y + (uint32_t)(((uint64_t)y * source_height) / height);
        uint32_t end = source_y +
                       (uint32_t)(((uint64_t)(y + 1) * source_height + height - 1) / height);
        if (end <= start) {
            end = start + 1;
        }
        if (end > source_y + source_height) {
            end = source_y + source_height;
        }
        s_scale_y0[y] = (uint16_t)start;
        s_scale_y1[y] = (uint16_t)end;
    }
}

/*
 * Box-filter the decoded RGB565 image down to the display size.  Averaging
 * the source colours first keeps the downscaled photo much cleaner than
 * nearest-neighbour sampling, and doing it once here avoids LVGL's expensive
 * per-redraw software transform.
 */
static void photo_scale_rgb565(const uint8_t *source, uint32_t source_stride,
                               uint8_t *destination, uint32_t width, uint32_t height)
{
    for (uint32_t y = 0; y < height; ++y) {
        uint32_t y0 = s_scale_y0[y];
        uint32_t y1 = s_scale_y1[y];
        uint16_t *destination_row = (uint16_t *)(destination + (size_t)y * width * 2u);
        for (uint32_t x = 0; x < width; ++x) {
            uint32_t x0 = s_scale_x0[x];
            uint32_t x1 = s_scale_x1[x];
            uint32_t red = 0;
            uint32_t green = 0;
            uint32_t blue = 0;
            uint32_t count = 0;
            for (uint32_t sy = y0; sy < y1; ++sy) {
                const uint16_t *source_row =
                    (const uint16_t *)(source + (size_t)sy * source_stride);
                for (uint32_t sx = x0; sx < x1; ++sx) {
                    uint16_t pixel = source_row[sx];
                    red += (pixel >> 11) & 0x1Fu;
                    green += (pixel >> 5) & 0x3Fu;
                    blue += pixel & 0x1Fu;
                    count++;
                }
            }
            if (count == 0) {
                count = 1;
            }
            uint32_t r = red / count;
            uint32_t g = green / count;
            uint32_t b = blue / count;
            destination_row[x] = (uint16_t)((r << 11) | (g << 5) | b);
        }
    }
}

/*
 * Decode a JPEG and scale/crop it to the viewer's display size.  The caller
 * holds s_load_lock so only one JPEG decode and one PPA client are in use at
 * a time.  The returned buffer is owned by the caller.
 */
static bool photo_build_display(const char *path, int ppa_index, uint8_t **pixels_out,
                                lv_image_dsc_t *descriptor_out)
{
    int64_t load_start = esp_timer_get_time();
    uint8_t *pixels = NULL;
    lv_image_dsc_t descriptor;
    if (!photo_decode_jpeg(path, &pixels, &descriptor)) {
        ESP_LOGW(TAG, "Could not decode %s", path);
        return false;
    }

    int64_t scale_start = esp_timer_get_time();
    uint32_t width = descriptor.header.w;
    uint32_t height = descriptor.header.h;
    uint32_t crop_x = 0;
    uint32_t crop_y = 0;
    uint32_t crop_w = width;
    uint32_t crop_h = height;
    photo_cover_crop(width, height, &crop_x, &crop_y, &crop_w, &crop_h);

    size_t display_bytes = (size_t)PHOTO_VIEW_AREA_W * PHOTO_VIEW_AREA_H * 2u;
    size_t allocated_display = 0;
    uint8_t *display = photo_alloc_display(display_bytes, &allocated_display);
    if (display == NULL) {
        free(pixels);
        return false;
    }
    uint32_t padded_height =
        descriptor.header.stride != 0
            ? (uint32_t)(descriptor.data_size / descriptor.header.stride)
            : 0;
    bool scaled = photo_scale_ppa(ppa_index, pixels, descriptor.header.stride / 2u,
                                  padded_height, crop_x, crop_y, crop_w, crop_h, display,
                                  allocated_display);
    if (!scaled) {
        photo_prepare_scale(crop_x, crop_y, crop_w, crop_h, PHOTO_VIEW_AREA_W,
                            PHOTO_VIEW_AREA_H);
        photo_scale_rgb565(pixels, descriptor.header.stride, display, PHOTO_VIEW_AREA_W,
                           PHOTO_VIEW_AREA_H);
    }
    free(pixels);
    int64_t scale_done = esp_timer_get_time();

    lv_image_dsc_t display_descriptor;
    memset(&display_descriptor, 0, sizeof(display_descriptor));
    display_descriptor.header.magic = LV_IMAGE_HEADER_MAGIC;
    display_descriptor.header.cf = LV_COLOR_FORMAT_RGB565;
    display_descriptor.header.w = PHOTO_VIEW_AREA_W;
    display_descriptor.header.h = PHOTO_VIEW_AREA_H;
    display_descriptor.header.stride = PHOTO_VIEW_AREA_W * 2u;
    display_descriptor.data_size = (uint32_t)display_bytes;
    display_descriptor.data = display;

    *pixels_out = display;
    *descriptor_out = display_descriptor;
    int64_t load_done = esp_timer_get_time();
    const char *name = strrchr(path, '/');
    name = name != NULL ? name + 1 : path;
    ESP_LOGD(TAG, "%s %s: read %lld ms, decode %lld ms, scale %lld ms, total %lld ms%s",
             ppa_index == 1 ? "Prefetch" : "Photo", name,
             (long long)(s_last_read_us / 1000), (long long)(s_last_decode_us / 1000),
             (long long)((scale_done - scale_start) / 1000),
             (long long)((load_done - load_start) / 1000), scaled ? "" : " (software)");
    return true;
}

static bool photo_cache_contains_locked(const char *name)
{
    for (int i = 0; i < PHOTO_CACHE_SLOTS; ++i) {
        if (s_cache[i].used && strcmp(s_cache[i].name, name) == 0) {
            return true;
        }
    }
    return false;
}

static bool photo_cache_contains(const char *name)
{
    if (s_cache_lock == NULL) {
        return false;
    }
    xSemaphoreTake(s_cache_lock, portMAX_DELAY);
    bool found = photo_cache_contains_locked(name);
    xSemaphoreGive(s_cache_lock);
    return found;
}

static bool photo_cache_take(const char *name, uint8_t **pixels_out,
                             lv_image_dsc_t *descriptor_out)
{
    if (s_cache_lock == NULL) {
        return false;
    }
    bool found = false;
    xSemaphoreTake(s_cache_lock, portMAX_DELAY);
    for (int i = 0; i < PHOTO_CACHE_SLOTS; ++i) {
        if (s_cache[i].used && strcmp(s_cache[i].name, name) == 0) {
            *pixels_out = s_cache[i].pixels;
            *descriptor_out = s_cache[i].descriptor;
            s_cache[i].pixels = NULL;
            s_cache[i].used = false;
            s_cache[i].stamp = ++s_cache_stamp;
            found = true;
            break;
        }
    }
    xSemaphoreGive(s_cache_lock);
    return found;
}

static void photo_cache_store(const char *name, uint8_t *pixels,
                              const lv_image_dsc_t *descriptor, uint32_t generation)
{
    if (s_cache_lock == NULL) {
        free(pixels);
        return;
    }
    xSemaphoreTake(s_cache_lock, portMAX_DELAY);
    if (generation != s_cache_generation) {
        xSemaphoreGive(s_cache_lock);
        free(pixels);
        return;
    }
    int victim = -1;
    for (int i = 0; i < PHOTO_CACHE_SLOTS; ++i) {
        if (s_cache[i].used && strcmp(s_cache[i].name, name) == 0) {
            victim = i;
            break;
        }
    }
    if (victim < 0) {
        for (int i = 0; i < PHOTO_CACHE_SLOTS; ++i) {
            if (!s_cache[i].used) {
                victim = i;
                break;
            }
        }
    }
    if (victim < 0) {
        uint32_t oldest = UINT32_MAX;
        for (int i = 0; i < PHOTO_CACHE_SLOTS; ++i) {
            if (s_cache[i].stamp < oldest) {
                oldest = s_cache[i].stamp;
                victim = i;
            }
        }
    }
    if (victim < 0) {
        xSemaphoreGive(s_cache_lock);
        free(pixels);
        return;
    }
    if (s_cache[victim].used && s_cache[victim].pixels != NULL) {
        free(s_cache[victim].pixels);
    }
    s_cache[victim].used = true;
    snprintf(s_cache[victim].name, sizeof(s_cache[victim].name), "%s", name);
    s_cache[victim].pixels = pixels;
    s_cache[victim].descriptor = *descriptor;
    s_cache[victim].stamp = ++s_cache_stamp;
    xSemaphoreGive(s_cache_lock);
}

static void photo_cache_clear(void)
{
    if (s_cache_lock != NULL) {
        xSemaphoreTake(s_cache_lock, portMAX_DELAY);
        for (int i = 0; i < PHOTO_CACHE_SLOTS; ++i) {
            if (s_cache[i].pixels != NULL) {
                free(s_cache[i].pixels);
            }
            memset(&s_cache[i], 0, sizeof(s_cache[i]));
        }
        s_prefetch_count = 0;
        s_cache_generation++;
        xSemaphoreGive(s_cache_lock);
    }
    s_displayed_valid = false;
    s_displayed_name[0] = '\0';
}

static void photo_cache_cancel_prefetch(void)
{
    if (s_cache_lock == NULL) {
        return;
    }
    xSemaphoreTake(s_cache_lock, portMAX_DELAY);
    s_prefetch_count = 0;
    s_cache_generation++;
    xSemaphoreGive(s_cache_lock);
}

static bool photo_prefetch_wanted(const char *name, uint32_t generation)
{
    if (s_cache_lock == NULL) {
        return false;
    }
    bool wanted = false;
    xSemaphoreTake(s_cache_lock, portMAX_DELAY);
    if (generation == s_cache_generation) {
        for (int i = 0; i < s_prefetch_count; ++i) {
            if (strcmp(name, s_prefetch[i].name) == 0) {
                wanted = true;
                break;
            }
        }
    }
    xSemaphoreGive(s_cache_lock);
    return wanted;
}

static void photo_prefetch_task(void *arg)
{
    (void)arg;
    for (;;) {
        if (xSemaphoreTake(s_prefetch_wake, portMAX_DELAY) != pdTRUE ||
            s_cache_lock == NULL) {
            continue;
        }
        photo_prefetch_request_t requests[2];
        uint32_t generation = 0;
        int count = 0;
        xSemaphoreTake(s_cache_lock, portMAX_DELAY);
        generation = s_cache_generation;
        count = s_prefetch_count;
        for (int i = 0; i < count && i < 2; ++i) {
            requests[i] = s_prefetch[i];
        }
        xSemaphoreGive(s_cache_lock);

        for (int i = 0; i < count; ++i) {
            const char *name = requests[i].name;
            if (!photo_prefetch_wanted(name, generation) || photo_cache_contains(name)) {
                continue;
            }
            if (s_load_lock == NULL || xSemaphoreTake(s_load_lock, portMAX_DELAY) != pdTRUE) {
                continue;
            }
            if (photo_prefetch_wanted(name, generation) && !photo_cache_contains(name)) {
                uint8_t *pixels = NULL;
                lv_image_dsc_t descriptor;
                if (photo_build_display(requests[i].path, 1, &pixels, &descriptor)) {
                    photo_cache_store(name, pixels, &descriptor, generation);
                }
            }
            xSemaphoreGive(s_load_lock);
        }
    }
}

static bool photo_prefetch_init(void)
{
    if (s_cache_lock == NULL) {
        s_cache_lock = xSemaphoreCreateMutex();
        s_load_lock = xSemaphoreCreateMutex();
        s_prefetch_wake = xSemaphoreCreateBinary();
        if (s_cache_lock == NULL || s_load_lock == NULL || s_prefetch_wake == NULL) {
            ESP_LOGW(TAG, "Could not create photo prefetch synchronization");
            return false;
        }
    }
    if (s_prefetch_task == NULL) {
        BaseType_t created = xTaskCreatePinnedToCore(
            photo_prefetch_task, "photo_prefetch", PHOTO_PREFETCH_TASK_STACK, NULL,
            PHOTO_PREFETCH_TASK_PRIORITY, &s_prefetch_task, PHOTO_PREFETCH_TASK_CORE);
        if (created != pdPASS) {
            s_prefetch_task = NULL;
            ESP_LOGW(TAG, "Could not create the photo prefetch task");
            return false;
        }
    }
    return true;
}

static void photo_prefetch_neighbors(void)
{
    if (s_cache_lock == NULL || s_prefetch_task == NULL) {
        return;
    }
    photo_prefetch_request_t requests[2];
    int count = 0;
    if (s_file_count > 1) {
        size_t indexes[2] = {
            (s_index + 1) % s_file_count,
            (s_index + s_file_count - 1) % s_file_count,
        };
        for (int i = 0; i < 2; ++i) {
            if (i == 1 && indexes[1] == indexes[0]) {
                continue;
            }
            const char *name = s_files[indexes[i]];
            if (s_displayed_valid && strcmp(name, s_displayed_name) == 0) {
                continue;
            }
            if (photo_cache_contains(name)) {
                continue;
            }
            int length = snprintf(requests[count].path, sizeof(requests[count].path),
                                  "%s/%s", s_directory, name);
            if (length < 0 || length >= (int)sizeof(requests[count].path)) {
                continue;
            }
            snprintf(requests[count].name, sizeof(requests[count].name), "%s", name);
            count++;
            if (count >= 2) {
                break;
            }
        }
    }
    xSemaphoreTake(s_cache_lock, portMAX_DELAY);
    s_prefetch_count = count;
    for (int i = 0; i < count; ++i) {
        s_prefetch[i] = requests[i];
    }
    xSemaphoreGive(s_cache_lock);
    if (count > 0) {
        xSemaphoreGive(s_prefetch_wake);
    }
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
    int64_t load_start = esp_timer_get_time();
    const char *name = s_files[s_index];
    char path[PHOTO_VIEW_PATH_MAX];
    int length = snprintf(path, sizeof(path), "%s/%s", s_directory, name);
    if (length < 0 || length >= (int)sizeof(path)) {
        if (s_image == NULL) {
            photo_viewer_show_message(STR_CAMERA_PHOTO_FAILED);
        }
        return;
    }

    uint8_t *pixels = NULL;
    lv_image_dsc_t descriptor;
    bool from_cache = photo_cache_take(name, &pixels, &descriptor);
    if (!from_cache) {
        bool loaded = false;
        if (s_load_lock == NULL) {
            loaded = photo_build_display(path, 0, &pixels, &descriptor);
        } else {
            xSemaphoreTake(s_load_lock, portMAX_DELAY);
            from_cache = photo_cache_take(name, &pixels, &descriptor);
            if (!from_cache) {
                loaded = photo_build_display(path, 0, &pixels, &descriptor);
            }
            xSemaphoreGive(s_load_lock);
        }
        if (!from_cache && !loaded) {
            if (s_image == NULL) {
                photo_viewer_show_message(STR_CAMERA_PHOTO_FAILED);
            }
            ESP_LOGW(TAG, "Could not display %s", path);
            return;
        }
    }

    /*
     * The new image is ready.  Swap it in and keep the image we are leaving
     * in the cache so going back is also instant.
     */
    if (s_image != NULL) {
        lv_obj_delete(s_image);
        s_image = NULL;
    }
    if (s_pixels != NULL) {
        uint8_t *old_pixels = s_pixels;
        s_pixels = NULL;
        if (s_displayed_valid) {
            photo_cache_store(s_displayed_name, old_pixels, &s_descriptor, s_cache_generation);
        } else {
            free(old_pixels);
        }
    }
    memset(&s_descriptor, 0, sizeof(s_descriptor));
    s_pixels = pixels;
    s_descriptor = descriptor;
    s_image = lv_image_create(s_area);
    lv_obj_set_clickable(s_image, false);
    lv_image_set_src(s_image, &s_descriptor);
    lv_obj_set_size(s_image, PHOTO_VIEW_AREA_W, PHOTO_VIEW_AREA_H);
    lv_obj_set_hidden(s_image, false);
    snprintf(s_displayed_name, sizeof(s_displayed_name), "%s", name);
    s_displayed_valid = true;
    if (s_title != NULL) {
        ui_label_set_text(s_title, name);
    }
    if (s_count != NULL) {
        char count[32];
        snprintf(count, sizeof(count), "%u / %u", (unsigned)(s_index + 1),
                 (unsigned)s_file_count);
        ui_label_set_text(s_count, count);
    }
    if (s_message != NULL) {
        lv_obj_set_hidden(s_message, true);
    }
    photo_prefetch_neighbors();
    int64_t load_done = esp_timer_get_time();
    ESP_LOGD(TAG, "Viewer %s: %s, total %lld ms", name, from_cache ? "cache" : "loaded",
             (long long)((load_done - load_start) / 1000));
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
    photo_cache_clear();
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
    if (!photo_prefetch_init()) {
        ESP_LOGW(TAG, "Photo prefetch is disabled");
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
