#include "app_media.h"

#include <dirent.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "app_shell.h"
#include "audio_player.h"
#include "driver/jpeg_decode.h"
#include "storage.h"
#include "theme.h"
#include "ui_kit.h"

#define MEDIA_PATH_MAX 512
#define MEDIA_NAME_MAX 256
#define MEDIA_MAX_ENTRIES 96
#define MEDIA_VIEW_W 1180
#define MEDIA_VIEW_H 560
#define MEDIA_MAX_JPEG_FILE (24u * 1024u * 1024u)
#define MEDIA_MAX_IMAGE_PIXELS 4000000u
#define MEDIA_MAX_IMAGE_DIM 8192u

typedef struct {
    char name[MEDIA_NAME_MAX];
    bool is_dir;
    bool is_audio;
    bool is_image;
    uint64_t size;
} media_entry_t;

static media_entry_t s_entries[MEDIA_MAX_ENTRIES];
static size_t s_entry_count;
static char s_cwd[MEDIA_PATH_MAX];
static int s_volume;
static bool s_last_mounted;

static lv_obj_t *s_path_label;
static lv_obj_t *s_list;
static lv_obj_t *s_up_button;
static lv_obj_t *s_sd_button;
static lv_obj_t *s_usb_button;
static lv_obj_t *s_player_title;
static lv_obj_t *s_player_state;
static lv_obj_t *s_player_time;
static lv_obj_t *s_play_button;
static lv_obj_t *s_stop_button;
static lv_obj_t *s_volume_slider;
static lv_obj_t *s_volume_value;

static char s_audio_path[MEDIA_PATH_MAX];

static lv_obj_t *s_viewer_overlay;
static lv_obj_t *s_viewer_image;
static lv_image_dsc_t s_viewer_dsc;
static uint8_t *s_viewer_pixels;

static const char *volume_root(void)
{
    return s_volume ? STORAGE_USB_ROOT : STORAGE_SD_ROOT;
}

static bool volume_mounted(void)
{
    return s_volume ? storage_usb_mounted() : storage_sd_mounted();
}

static const char *volume_name(void)
{
    return s_volume ? i18n(STR_USB_DRIVE) : i18n(STR_SD_CARD);
}

static const char *volume_missing_text(void)
{
    return s_volume ? i18n(STR_FILES_USB_MOUNT_MISSING) : i18n(STR_FILES_MOUNT_MISSING);
}

static void update_path_label(void)
{
    if (s_path_label == NULL) {
        return;
    }
    const char *root = volume_root();
    size_t root_length = strlen(root);
    if (strncmp(s_cwd, root, root_length) == 0) {
        const char *relative = s_cwd + root_length;
        ui_label_set_text(s_path_label, relative[0] ? relative : volume_name());
    } else {
        ui_label_set_text(s_path_label, s_cwd);
    }
}

static void update_volume_buttons(void)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *buttons[2] = {s_sd_button, s_usb_button};
    for (int i = 0; i < 2; ++i) {
        lv_obj_t *button = buttons[i];
        if (button == NULL) {
            continue;
        }
        bool active = s_volume == i;
        lv_obj_set_style_bg_color(button, lv_color_hex(active ? theme->accent : theme->panel),
                                  LV_PART_MAIN);
        lv_obj_set_style_bg_opa(button, active ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_t *label = ui_button_label(button);
        if (label != NULL) {
            lv_obj_set_style_text_color(label,
                                        lv_color_hex(active ? theme->on_accent : theme->muted),
                                        LV_PART_MAIN);
        }
    }
}

static bool is_audio_name(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot != NULL && (strcasecmp(dot, ".mp3") == 0 || strcasecmp(dot, ".wav") == 0);
}

static bool is_image_name(const char *name)
{
    const char *dot = strrchr(name, '.');
    return dot != NULL && (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0);
}

static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static bool join_path(const char *directory, const char *name, char *out, size_t size)
{
    size_t d = strlen(directory);
    size_t n = strlen(name);
    if (d + 1 + n >= size) {
        return false;
    }
    memcpy(out, directory, d);
    out[d] = '/';
    memcpy(out + d + 1, name, n + 1);
    return true;
}

static int media_compare(const void *left, const void *right)
{
    const media_entry_t *a = (const media_entry_t *)left;
    const media_entry_t *b = (const media_entry_t *)right;
    if (a->is_dir != b->is_dir) {
        return a->is_dir ? -1 : 1;
    }
    return strcasecmp(a->name, b->name);
}

static void format_size(uint64_t size, char *out, size_t capacity)
{
    if (size < 1024) {
        snprintf(out, capacity, "%llu B", (unsigned long long)size);
    } else if (size < 1024u * 1024u) {
        snprintf(out, capacity, "%.1f KB", (double)size / 1024.0);
    } else {
        snprintf(out, capacity, "%.1f MB", (double)size / (1024.0 * 1024.0));
    }
}

static void close_image_viewer(void)
{
    if (s_viewer_overlay != NULL) {
        lv_obj_delete(s_viewer_overlay);
        s_viewer_overlay = NULL;
    }
    s_viewer_image = NULL;
    if (s_viewer_pixels != NULL) {
        free(s_viewer_pixels);
        s_viewer_pixels = NULL;
    }
    memset(&s_viewer_dsc, 0, sizeof(s_viewer_dsc));
}

static void viewer_close_clicked(lv_event_t *event)
{
    (void)event;
    close_image_viewer();
}

static bool decode_jpeg(const char *path, uint8_t **pixels_out, lv_image_dsc_t *descriptor)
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
    if (file_size <= 0 || (uint32_t)file_size > MEDIA_MAX_JPEG_FILE) {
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
    uint8_t *input = (uint8_t *)jpeg_alloc_decoder_mem((size_t)file_size, &input_cfg,
                                                       &allocated_input);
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
    if (jpeg_decoder_get_info(input, (uint32_t)file_size, &info) != ESP_OK ||
        info.width == 0 || info.height == 0 || info.width > MEDIA_MAX_IMAGE_DIM ||
        info.height > MEDIA_MAX_IMAGE_DIM ||
        (uint64_t)info.width * info.height > MEDIA_MAX_IMAGE_PIXELS) {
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
    uint8_t *output = (uint8_t *)jpeg_alloc_decoder_mem(output_bytes, &output_cfg,
                                                        &allocated_output);
    if (output == NULL) {
        free(input);
        return false;
    }

    jpeg_decoder_handle_t decoder = NULL;
    jpeg_decode_engine_cfg_t engine = { .timeout_ms = 2000 };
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
    esp_err_t err = jpeg_decoder_process(decoder, &config, input, (uint32_t)file_size,
                                         output, (uint32_t)allocated_output, &decoded_size);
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

static void open_image_viewer(const char *path)
{
    close_image_viewer();
    uint8_t *pixels = NULL;
    lv_image_dsc_t descriptor;
    bool decoded = decode_jpeg(path, &pixels, &descriptor);
    const theme_palette_t *theme = theme_palette();

    s_viewer_overlay = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_viewer_overlay);
    lv_obj_set_size(s_viewer_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_viewer_overlay, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_viewer_overlay, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_clickable(s_viewer_overlay, true);
    lv_obj_set_scrollable(s_viewer_overlay, false);
    lv_obj_set_flex_flow(s_viewer_overlay, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(s_viewer_overlay, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_viewer_overlay, 8, LV_PART_MAIN);

    lv_obj_t *header = lv_obj_create(s_viewer_overlay);
    lv_obj_remove_style_all(header);
    lv_obj_set_width(header, LV_PCT(100));
    lv_obj_set_height(header, 44);
    lv_obj_set_scrollable(header, false);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(header, 8, LV_PART_MAIN);
    lv_obj_t *title = ui_label(header, base_name(path), 18, 0xFFFFFFFF);
    lv_obj_set_flex_grow(title, 1);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    ui_button_i18n(header, STR_CLOSE, 100, 40, UI_BUTTON_SECONDARY, viewer_close_clicked, NULL);

    lv_obj_t *area = lv_obj_create(s_viewer_overlay);
    lv_obj_remove_style_all(area);
    lv_obj_set_width(area, LV_PCT(100));
    lv_obj_set_flex_grow(area, 1);
    lv_obj_set_scrollable(area, false);
    lv_obj_set_flex_flow(area, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(area, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(area, 0, LV_PART_MAIN);

    if (!decoded) {
        lv_obj_t *message = ui_label_i18n(area, STR_MEDIA_IMAGE_FAILED, 20, theme->muted);
        (void)message;
        return;
    }

    s_viewer_pixels = pixels;
    s_viewer_dsc = descriptor;
    uint32_t zoom = 256;
    uint32_t width = s_viewer_dsc.header.w;
    uint32_t height = s_viewer_dsc.header.h;
    if (width > MEDIA_VIEW_W || height > MEDIA_VIEW_H) {
        uint32_t width_zoom = (uint32_t)(((uint64_t)MEDIA_VIEW_W * 256u) / width);
        uint32_t height_zoom = (uint32_t)(((uint64_t)MEDIA_VIEW_H * 256u) / height);
        zoom = width_zoom < height_zoom ? width_zoom : height_zoom;
        if (zoom < 16) {
            zoom = 16;
        }
    }
    s_viewer_image = lv_image_create(area);
    lv_image_set_src(s_viewer_image, &s_viewer_dsc);
    lv_obj_set_size(s_viewer_image,
                    (int32_t)(((uint64_t)width * zoom) / 256u),
                    (int32_t)(((uint64_t)height * zoom) / 256u));
    lv_image_set_scale(s_viewer_image, zoom);
    lv_image_set_antialias(s_viewer_image, true);
    lv_obj_set_clickable(s_viewer_image, false);
}

static void load_directory(void);

static void deferred_load(void *arg)
{
    (void)arg;
    load_directory();
}

static void row_clicked(lv_event_t *event)
{
    size_t index = (size_t)(intptr_t)lv_event_get_user_data(event);
    if (index >= s_entry_count) {
        return;
    }
    const media_entry_t *entry = &s_entries[index];
    char path[MEDIA_PATH_MAX];
    if (!join_path(s_cwd, entry->name, path, sizeof(path))) {
        return;
    }

    if (entry->is_dir) {
        snprintf(s_cwd, sizeof(s_cwd), "%s", path);
        s_entry_count = 0;
        update_path_label();
        lv_async_call(deferred_load, NULL);
        return;
    } else if (entry->is_audio) {
        snprintf(s_audio_path, sizeof(s_audio_path), "%s", path);
        if (s_player_title != NULL) {
            ui_label_set_text(s_player_title, entry->name);
        }
        (void)audio_player_play(path);
        return;
    } else if (entry->is_image) {
        open_image_viewer(path);
        return;
    }
}

static void load_directory(void)
{
    if (s_list == NULL) {
        return;
    }
    lv_obj_clean(s_list);
    s_entry_count = 0;
    update_path_label();
    update_volume_buttons();
    ui_button_set_enabled(s_up_button, volume_mounted() && strcmp(s_cwd, volume_root()) != 0);
    if (!volume_mounted()) {
        lv_obj_t *message = ui_label(s_list, volume_missing_text(), 16,
                                     theme_palette()->muted);
        lv_obj_set_width(message, LV_PCT(100));
        lv_obj_set_style_text_align(message, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        return;
    }

    DIR *directory = opendir(s_cwd);
    if (directory == NULL) {
        lv_obj_t *message = ui_label_i18n(s_list, STR_MEDIA_OPEN_FAILED, 16,
                                          theme_palette()->muted);
        lv_obj_set_width(message, LV_PCT(100));
        lv_obj_set_style_text_align(message, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        return;
    }
    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL &&
           s_entry_count < MEDIA_MAX_ENTRIES) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        bool audio = is_audio_name(entry->d_name);
        bool image = is_image_name(entry->d_name);
        char path[MEDIA_PATH_MAX];
        if (!join_path(s_cwd, entry->d_name, path, sizeof(path))) {
            continue;
        }
        struct stat info;
        if (stat(path, &info) != 0) {
            continue;
        }
        bool is_dir = S_ISDIR(info.st_mode);
        if (!is_dir && !audio && !image) {
            continue;
        }
        media_entry_t *slot = &s_entries[s_entry_count++];
        snprintf(slot->name, sizeof(slot->name), "%s", entry->d_name);
        slot->is_dir = is_dir;
        slot->is_audio = !is_dir && audio;
        slot->is_image = !is_dir && image;
        slot->size = is_dir ? 0 : (uint64_t)info.st_size;
    }
    closedir(directory);
    qsort(s_entries, s_entry_count, sizeof(s_entries[0]), media_compare);

    if (s_entry_count == 0) {
        lv_obj_t *message = ui_label_i18n(s_list, STR_MEDIA_EMPTY, 16,
                                          theme_palette()->muted);
        lv_obj_set_width(message, LV_PCT(100));
        lv_obj_set_style_text_align(message, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        return;
    }

    const theme_palette_t *theme = theme_palette();
    for (size_t i = 0; i < s_entry_count; ++i) {
        const media_entry_t *entry_data = &s_entries[i];
        lv_obj_t *row = lv_obj_create(s_list);
        lv_obj_remove_style_all(row);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, 48);
        lv_obj_set_scrollable(row, false);
        lv_obj_set_clickable(row, true);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_left(row, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_right(row, 12, LV_PART_MAIN);
        lv_obj_set_style_pad_column(row, 8, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_hex(theme->border), LV_PART_MAIN);
        lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
        lv_obj_set_style_bg_color(row, lv_color_hex(theme->panel_alt), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_add_event_cb(row, row_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        const char *symbol = entry_data->is_dir ? LV_SYMBOL_DIRECTORY
                             : entry_data->is_audio ? LV_SYMBOL_AUDIO
                                                    : LV_SYMBOL_IMAGE;
        lv_obj_t *icon = ui_label(row, symbol, 18, theme->accent);
        lv_obj_set_style_text_font(icon, ui_symbol_font(18), LV_PART_MAIN);
        lv_obj_t *name = ui_label(row, entry_data->name, 18, theme->text);
        lv_obj_set_flex_grow(name, 1);
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        char info[32];
        if (entry_data->is_dir) {
            snprintf(info, sizeof(info), "%s", i18n(STR_FILES_FOLDER));
        } else {
            format_size(entry_data->size, info, sizeof(info));
        }
        lv_obj_t *meta = ui_label(row, info, 14, theme->muted);
        (void)meta;
    }
}

static void format_time(uint32_t milliseconds, char *out, size_t capacity)
{
    uint32_t seconds = milliseconds / 1000u;
    snprintf(out, capacity, "%lu:%02lu", (unsigned long)(seconds / 60u),
             (unsigned long)(seconds % 60u));
}

static void update_player_ui(void)
{
    if (s_player_state == NULL) {
        return;
    }
    const theme_palette_t *theme = theme_palette();
    audio_player_state_t state = audio_player_state();

    i18n_str_t state_text;
    uint32_t state_color;
    switch (state) {
    case AUDIO_STATE_PLAYING:
        state_text = STR_MEDIA_PLAYING;
        state_color = theme->success;
        break;
    case AUDIO_STATE_PAUSED:
        state_text = STR_MEDIA_PAUSED;
        state_color = theme->warning;
        break;
    case AUDIO_STATE_ERROR:
        state_text = STR_MEDIA_ERROR;
        state_color = theme->danger;
        break;
    default:
        state_text = STR_MEDIA_IDLE;
        state_color = theme->muted;
        break;
    }
    ui_label_set_i18n(s_player_state, state_text);
    lv_obj_set_style_text_color(s_player_state, lv_color_hex(state_color), LV_PART_MAIN);

    bool has_audio = s_audio_path[0] != '\0';
    ui_label_set_text(s_player_title, has_audio ? base_name(s_audio_path) : i18n(STR_MEDIA_NOTHING));

    if (state == AUDIO_STATE_ERROR) {
        ui_label_set_text(s_player_time, audio_player_error());
        lv_obj_set_style_text_color(s_player_time, lv_color_hex(theme->danger), LV_PART_MAIN);
    } else {
        char position[16];
        char duration[16];
        char line[40];
        format_time(audio_player_position_ms(), position, sizeof(position));
        format_time(audio_player_duration_ms(), duration, sizeof(duration));
        snprintf(line, sizeof(line), "%s / %s", position, duration);
        ui_label_set_text(s_player_time, line);
        lv_obj_set_style_text_color(s_player_time, lv_color_hex(theme->muted), LV_PART_MAIN);
    }

    ui_button_set_text_i18n(s_play_button,
                            state == AUDIO_STATE_PLAYING ? STR_MEDIA_PAUSE : STR_MEDIA_PLAY);
    ui_button_set_enabled(s_play_button, has_audio || state == AUDIO_STATE_PLAYING ||
                                           state == AUDIO_STATE_PAUSED);
    ui_button_set_enabled(s_stop_button, state == AUDIO_STATE_PLAYING ||
                                            state == AUDIO_STATE_PAUSED);
}

static void play_pause_clicked(lv_event_t *event)
{
    (void)event;
    audio_player_state_t state = audio_player_state();
    if (state == AUDIO_STATE_PLAYING) {
        audio_player_pause(true);
    } else if (state == AUDIO_STATE_PAUSED) {
        audio_player_pause(false);
    } else if (s_audio_path[0] != '\0') {
        audio_player_play(s_audio_path);
    }
}

static void stop_clicked(lv_event_t *event)
{
    (void)event;
    audio_player_stop();
}

static void volume_changed(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    int value = (int)lv_slider_get_value(s_volume_slider);
    if (code == LV_EVENT_RELEASED) {
        audio_player_set_volume((uint8_t)value);
        audio_player_save_volume();
        return;
    }
    audio_player_set_volume((uint8_t)value);
    char text[8];
    snprintf(text, sizeof(text), "%d", value);
    ui_label_set_text(s_volume_value, text);
}

static void up_clicked(lv_event_t *event)
{
    (void)event;
    const char *root = volume_root();
    if (strcmp(s_cwd, root) == 0) {
        return;
    }
    char *slash = strrchr(s_cwd, '/');
    if (slash == NULL) {
        return;
    }
    *slash = '\0';
    if (strlen(s_cwd) < strlen(root)) {
        snprintf(s_cwd, sizeof(s_cwd), "%s", root);
    }
    load_directory();
}

static void switch_volume(int volume)
{
    if (s_volume == volume) {
        return;
    }
    s_volume = volume;
    snprintf(s_cwd, sizeof(s_cwd), "%s", volume_root());
    s_last_mounted = volume_mounted();
    load_directory();
}

static void sd_clicked(lv_event_t *event)
{
    (void)event;
    switch_volume(0);
}

static void usb_clicked(lv_event_t *event)
{
    (void)event;
    switch_volume(1);
}

static void refresh_clicked(lv_event_t *event)
{
    (void)event;
    load_directory();
}

static lv_obj_t *make_top_bar(lv_obj_t *root)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *bar = lv_obj_create(root);
    lv_obj_remove_style_all(bar);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, 44);
    lv_obj_set_scrollable(bar, false);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bar, 8, LV_PART_MAIN);
    s_up_button = ui_button_icon(bar, LV_SYMBOL_UP, 44, 44, UI_BUTTON_SECONDARY, up_clicked, NULL);
    s_sd_button = ui_button_icon(bar, LV_SYMBOL_SD_CARD, 40, 44, UI_BUTTON_GHOST, sd_clicked, NULL);
    s_usb_button = ui_button_icon(bar, LV_SYMBOL_USB, 40, 44, UI_BUTTON_GHOST, usb_clicked, NULL);
    s_path_label = ui_label(bar, "", 16, theme->muted);
    lv_obj_set_flex_grow(s_path_label, 1);
    lv_label_set_long_mode(s_path_label, LV_LABEL_LONG_DOT);
    ui_button_icon(bar, LV_SYMBOL_REFRESH, 44, 44, UI_BUTTON_SECONDARY, refresh_clicked, NULL);
    return bar;
}

static void make_player_card(lv_obj_t *root)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *card = ui_card(root);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(card, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_row(card, 6, LV_PART_MAIN);

    lv_obj_t *caption_row = lv_obj_create(card);
    lv_obj_remove_style_all(caption_row);
    lv_obj_set_width(caption_row, LV_PCT(100));
    lv_obj_set_height(caption_row, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(caption_row, false);
    lv_obj_set_flex_flow(caption_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(caption_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(caption_row, 8, LV_PART_MAIN);
    ui_label_i18n(caption_row, STR_MEDIA_NOW_PLAYING, 14, theme->muted);
    lv_obj_t *spacer = lv_obj_create(caption_row);
    lv_obj_remove_style_all(spacer);
    lv_obj_set_size(spacer, 1, 1);
    lv_obj_set_flex_grow(spacer, 1);
    s_player_state = ui_label(caption_row, "", 14, theme->muted);

    s_player_title = ui_label(card, i18n(STR_MEDIA_NOTHING), 18, theme->text);
    lv_obj_set_width(s_player_title, LV_PCT(100));
    lv_label_set_long_mode(s_player_title, LV_LABEL_LONG_DOT);
    s_player_time = ui_label(card, "", 14, theme->muted);
    lv_obj_set_width(s_player_time, LV_PCT(100));
    lv_label_set_long_mode(s_player_time, LV_LABEL_LONG_DOT);

    lv_obj_t *controls = lv_obj_create(card);
    lv_obj_remove_style_all(controls);
    lv_obj_set_width(controls, LV_PCT(100));
    lv_obj_set_height(controls, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(controls, false);
    lv_obj_set_flex_flow(controls, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(controls, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(controls, 8, LV_PART_MAIN);
    s_play_button = ui_button_i18n(controls, STR_MEDIA_PLAY, 110, 40, UI_BUTTON_PRIMARY,
                                   play_pause_clicked, NULL);
    s_stop_button = ui_button_i18n(controls, STR_STOP, 96, 40, UI_BUTTON_SECONDARY,
                                   stop_clicked, NULL);
    ui_label_i18n(controls, STR_MEDIA_VOLUME, 14, theme->muted);
    s_volume_slider = lv_slider_create(controls);
    ui_style_slider(s_volume_slider);
    lv_obj_set_height(s_volume_slider, 28);
    lv_obj_set_ext_click_area(s_volume_slider, 16);
    lv_obj_set_flex_grow(s_volume_slider, 1);
    lv_slider_set_range(s_volume_slider, 0, 100);
    lv_slider_set_value(s_volume_slider, audio_player_volume(), LV_ANIM_OFF);
    lv_obj_add_event_cb(s_volume_slider, volume_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_volume_slider, volume_changed, LV_EVENT_RELEASED, NULL);
    s_volume_value = ui_label(controls, "", 16, theme->text);
    lv_obj_set_width(s_volume_value, 52);
    char volume_text[8];
    snprintf(volume_text, sizeof(volume_text), "%u", audio_player_volume());
    ui_label_set_text(s_volume_value, volume_text);
}

lv_obj_t *app_media_create(lv_obj_t *parent)
{
    const theme_palette_t *theme = theme_palette();
    close_image_viewer();
    s_path_label = NULL;
    s_list = NULL;
    s_up_button = NULL;
    s_sd_button = NULL;
    s_usb_button = NULL;
    s_player_title = NULL;
    s_player_state = NULL;
    s_player_time = NULL;
    s_play_button = NULL;
    s_stop_button = NULL;
    s_volume_slider = NULL;
    s_volume_value = NULL;
    snprintf(s_cwd, sizeof(s_cwd), "%s", volume_root());
    const char *launch_arg = app_shell_launch_arg();
    if (launch_arg != NULL && launch_arg[0] == '/') {
        bool sd_path = strcmp(launch_arg, STORAGE_SD_ROOT) == 0 ||
                       strncmp(launch_arg, STORAGE_SD_ROOT "/",
                               strlen(STORAGE_SD_ROOT) + 1) == 0;
        bool usb_path = strcmp(launch_arg, STORAGE_USB_ROOT) == 0 ||
                        strncmp(launch_arg, STORAGE_USB_ROOT "/",
                                strlen(STORAGE_USB_ROOT) + 1) == 0;
        if ((sd_path || usb_path) && strstr(launch_arg, "..") == NULL) {
            struct stat info;
            if (stat(launch_arg, &info) == 0 && S_ISDIR(info.st_mode)) {
                s_volume = usb_path ? 1 : 0;
                snprintf(s_cwd, sizeof(s_cwd), "%s", launch_arg);
            }
        }
    }
    s_last_mounted = volume_mounted();

    lv_obj_t *root = lv_obj_create(parent);
    ui_apply_screen(root);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_scrollable(root, false);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);
    lv_obj_set_style_bg_color(root, lv_color_hex(theme->bg), LV_PART_MAIN);

    make_top_bar(root);
    make_player_card(root);

    s_list = lv_obj_create(root);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_width(s_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_list, 1);
    lv_obj_set_style_bg_color(s_list, lv_color_hex(theme->panel), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_list, lv_color_hex(theme->border), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_list, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(s_list, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_list, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_list, true);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);

    load_directory();
    update_player_ui();
    return root;
}

void app_media_tick(void)
{
    if (s_list == NULL) {
        return;
    }
    update_player_ui();
    bool mounted = volume_mounted();
    if (mounted != s_last_mounted) {
        s_last_mounted = mounted;
        load_directory();
    }
}

void app_media_close(void)
{
    close_image_viewer();
    audio_player_stop();
    s_path_label = NULL;
    s_list = NULL;
    s_up_button = NULL;
    s_sd_button = NULL;
    s_usb_button = NULL;
    s_player_title = NULL;
    s_player_state = NULL;
    s_player_time = NULL;
    s_play_button = NULL;
    s_stop_button = NULL;
    s_volume_slider = NULL;
    s_volume_value = NULL;
}
