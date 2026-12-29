#include "app_editor.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "app_shell.h"
#include "storage.h"
#include "theme.h"
#include "ui_kit.h"
#include "ui_prompt.h"

#define EDITOR_PATH_MAX 512
#define EDITOR_MAX_FILE_SIZE (256 * 1024)

typedef enum {
    CONFIRM_NEW = 0,
    CONFIRM_OPEN_FILES,
} editor_confirm_t;

static char s_path[EDITOR_PATH_MAX];
static bool s_dirty;
static bool s_loading;
static bool s_keyboard_visible;

static lv_obj_t *s_textarea;
static lv_obj_t *s_status;
static lv_obj_t *s_keyboard;
static lv_obj_t *s_confirm_overlay;
static editor_confirm_t s_confirm_action;

static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static void update_status(void)
{
    if (s_status == NULL) {
        return;
    }
    char text[EDITOR_PATH_MAX + 4];
    const char *name = s_path[0] ? base_name(s_path) : i18n(STR_EDITOR_UNTITLED);
    snprintf(text, sizeof(text), "%s%s", name, s_dirty ? " *" : "");
    ui_label_set_text(s_status, text);
    lv_obj_set_style_text_color(s_status, lv_color_hex(theme_palette()->muted), LV_PART_MAIN);
}

static void show_editor_error(i18n_str_t error)
{
    if (s_status != NULL) {
        ui_label_set_i18n(s_status, error);
        lv_obj_set_style_text_color(s_status, lv_color_hex(theme_palette()->danger),
                                    LV_PART_MAIN);
    }
}

static void apply_editor_font(void)
{
    if (s_textarea == NULL) {
        return;
    }
    const char *text = lv_textarea_get_text(s_textarea);
    bool non_ascii = false;
    for (const unsigned char *cursor = (const unsigned char *)text;
         cursor != NULL && *cursor != '\0'; ++cursor) {
        if (*cursor >= 0x80) {
            non_ascii = true;
            break;
        }
    }
    lv_obj_set_style_text_font(s_textarea,
                               non_ascii ? &lv_font_source_han_sans_sc_16_cjk
                                         : &lv_font_unscii_16,
                               LV_PART_MAIN);
}

static bool path_storage_mounted(const char *path)
{
    size_t sd_length = strlen(STORAGE_SD_ROOT);
    if (strncmp(path, STORAGE_SD_ROOT, sd_length) == 0) {
        return storage_sd_mounted();
    }
    size_t usb_length = strlen(STORAGE_USB_ROOT);
    if (strncmp(path, STORAGE_USB_ROOT, usb_length) == 0) {
        return storage_usb_mounted();
    }
    return false;
}

static bool write_document(const char *path)
{
    if (!path_storage_mounted(path) || s_textarea == NULL) {
        return false;
    }
    FILE *file = fopen(path, "w");
    if (file == NULL) {
        return false;
    }
    const char *text = lv_textarea_get_text(s_textarea);
    size_t length = strlen(text);
    bool ok = fwrite(text, 1, length, file) == length;
    if (fclose(file) != 0) {
        ok = false;
    }
    if (!ok) {
        return false;
    }

    snprintf(s_path, sizeof(s_path), "%s", path);
    s_dirty = false;
    update_status();
    return true;
}

static bool save_as_callback(const char *text, void *user_data)
{
    (void)user_data;
    if (text == NULL || text[0] == '\0' || strcmp(text, ".") == 0 || strcmp(text, "..") == 0 ||
        strchr(text, '/') != NULL || strlen(text) >= 200) {
        return false;
    }

    char directory[EDITOR_PATH_MAX];
    if (s_path[0] != '\0') {
        const char *slash = strrchr(s_path, '/');
        if (slash == NULL) {
            return false;
        }
        size_t length = (size_t)(slash - s_path);
        if (length == 0 || length >= sizeof(directory)) {
            return false;
        }
        memcpy(directory, s_path, length);
        directory[length] = '\0';
    } else {
        snprintf(directory, sizeof(directory), "%s", STORAGE_SD_ROOT);
    }

    char target[EDITOR_PATH_MAX];
    size_t directory_length = strlen(directory);
    size_t name_length = strlen(text);
    if (directory_length + 1 + name_length >= sizeof(target)) {
        return false;
    }
    memcpy(target, directory, directory_length);
    target[directory_length] = '/';
    memcpy(target + directory_length + 1, text, name_length + 1);
    return write_document(target);
}

static void open_save_as_prompt(void)
{
    const char *initial = s_path[0] ? base_name(s_path) : "untitled.txt";
    ui_prompt_open(STR_EDITOR_SAVE_AS, initial, save_as_callback, NULL);
}

static void save_document(bool force_dialog)
{
    if (force_dialog || s_path[0] == '\0') {
        open_save_as_prompt();
        return;
    }
    if (!write_document(s_path)) {
        show_editor_error(STR_EDITOR_SAVE_FAILED);
    }
}

static void new_document(void)
{
    s_path[0] = '\0';
    s_dirty = false;
    s_loading = true;
    lv_textarea_set_text(s_textarea, "");
    s_loading = false;
    apply_editor_font();
    update_status();
}

static void close_confirm(void)
{
    if (s_confirm_overlay != NULL) {
        lv_obj_delete(s_confirm_overlay);
        s_confirm_overlay = NULL;
    }
}

static void confirm_discard(lv_event_t *event)
{
    (void)event;
    editor_confirm_t action = s_confirm_action;
    close_confirm();
    if (action == CONFIRM_NEW) {
        new_document();
    } else {
        app_shell_open(APP_ID_FILES);
    }
}

static void cancel_confirm(lv_event_t *event)
{
    (void)event;
    close_confirm();
}

static void show_discard_confirm(editor_confirm_t action)
{
    close_confirm();
    s_confirm_action = action;
    const theme_palette_t *theme = theme_palette();
    s_confirm_overlay = ui_overlay_create(lv_layer_top());
    lv_obj_t *panel = ui_modal_panel(s_confirm_overlay, 560, 260);

    lv_obj_t *title = ui_label_i18n(panel, STR_EDITOR_DISCARD, 20, theme->text);
    lv_obj_set_width(title, 500);
    lv_obj_set_pos(title, 30, 40);
    lv_label_set_long_mode(title, LV_LABEL_LONG_WRAP);

    lv_obj_t *cancel = ui_button_i18n(panel, STR_FILES_CANCEL, 160, 48,
                                      UI_BUTTON_SECONDARY, cancel_confirm, NULL);
    lv_obj_set_pos(cancel, 170, 180);
    lv_obj_t *discard = ui_button_i18n(panel, STR_EDITOR_DISCARD_ACTION, 170, 48,
                                       UI_BUTTON_DANGER, confirm_discard, NULL);
    lv_obj_set_pos(discard, 350, 180);
}

static void new_clicked(lv_event_t *event)
{
    (void)event;
    if (s_dirty) {
        show_discard_confirm(CONFIRM_NEW);
    } else {
        new_document();
    }
}

static void open_clicked(lv_event_t *event)
{
    (void)event;
    if (s_dirty) {
        show_discard_confirm(CONFIRM_OPEN_FILES);
    } else {
        app_shell_open(APP_ID_FILES);
    }
}

static void save_clicked(lv_event_t *event)
{
    (void)event;
    save_document(false);
}

static void save_as_clicked(lv_event_t *event)
{
    (void)event;
    save_document(true);
}

static void keyboard_event(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
        s_keyboard_visible = false;
        lv_obj_set_hidden(s_keyboard, true);
    }
}

static void keyboard_toggle_clicked(lv_event_t *event)
{
    (void)event;
    s_keyboard_visible = !s_keyboard_visible;
    lv_obj_set_hidden(s_keyboard, !s_keyboard_visible);
    if (s_keyboard_visible) {
        ui_keyboard_show(s_keyboard, s_textarea);
    }
}

static void textarea_clicked(lv_event_t *event)
{
    (void)event;
    if (!s_keyboard_visible) {
        s_keyboard_visible = true;
        ui_keyboard_show(s_keyboard, s_textarea);
    }
}

static void text_changed(lv_event_t *event)
{
    (void)event;
    if (s_loading) {
        return;
    }
    s_dirty = true;
    update_status();
}

static bool load_document(const char *path)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return false;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return false;
    }
    long length = ftell(file);
    if (length < 0 || length > EDITOR_MAX_FILE_SIZE) {
        fclose(file);
        return false;
    }
    if (fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return false;
    }

    char *buffer = (char *)malloc((size_t)length + 1);
    if (buffer == NULL) {
        fclose(file);
        return false;
    }
    size_t read = fread(buffer, 1, (size_t)length, file);
    fclose(file);
    if (read != (size_t)length) {
        free(buffer);
        return false;
    }
    buffer[length] = '\0';
    if (memchr(buffer, '\0', (size_t)length) != NULL) {
        free(buffer);
        return false;
    }

    snprintf(s_path, sizeof(s_path), "%s", path);
    s_loading = true;
    lv_textarea_set_text(s_textarea, buffer);
    s_loading = false;
    s_dirty = false;
    free(buffer);
    apply_editor_font();
    update_status();
    return true;
}

void app_editor_close(void)
{
    close_confirm();
    ui_prompt_close();
}

lv_obj_t *app_editor_create(lv_obj_t *parent)
{
    const theme_palette_t *theme = theme_palette();
    close_confirm();
    ui_prompt_close();
    s_textarea = NULL;
    s_status = NULL;
    s_keyboard = NULL;
    s_keyboard_visible = true;

    lv_obj_t *root = lv_obj_create(parent);
    ui_apply_screen(root);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_scrollable(root, false);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);

    lv_obj_t *toolbar = lv_obj_create(root);
    lv_obj_remove_style_all(toolbar);
    lv_obj_set_width(toolbar, LV_PCT(100));
    lv_obj_set_height(toolbar, 44);
    lv_obj_set_scrollable(toolbar, false);
    lv_obj_set_flex_flow(toolbar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(toolbar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(toolbar, 8, LV_PART_MAIN);

    ui_button_i18n(toolbar, STR_EDITOR_NEW, 84, 44, UI_BUTTON_SECONDARY, new_clicked, NULL);
    ui_button_i18n(toolbar, STR_EDITOR_OPEN, 84, 44, UI_BUTTON_SECONDARY, open_clicked, NULL);
    ui_button_i18n(toolbar, STR_SAVE, 84, 44, UI_BUTTON_PRIMARY, save_clicked, NULL);
    ui_button_i18n(toolbar, STR_EDITOR_SAVE_AS, 116, 44, UI_BUTTON_SECONDARY,
                   save_as_clicked, NULL);
    ui_button_icon(toolbar, LV_SYMBOL_KEYBOARD, 44, 44, UI_BUTTON_SECONDARY,
                   keyboard_toggle_clicked, NULL);

    s_status = ui_label(toolbar, "", 16, theme->muted);
    lv_obj_set_width(s_status, 650);
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_DOT);

    s_textarea = lv_textarea_create(root);
    ui_style_textarea(s_textarea);
    lv_obj_set_width(s_textarea, LV_PCT(100));
    lv_obj_set_flex_grow(s_textarea, 1);
    lv_obj_set_style_pad_all(s_textarea, 12, LV_PART_MAIN);
    lv_obj_add_event_cb(s_textarea, text_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_textarea, textarea_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_add_state(s_textarea, LV_STATE_FOCUSED);
    apply_editor_font();

    s_keyboard = lv_keyboard_create(root);
    ui_style_keyboard(s_keyboard);
    lv_obj_set_size(s_keyboard, LV_PCT(100), 330);
    lv_keyboard_set_textarea(s_keyboard, s_textarea);
    lv_keyboard_set_mode(s_keyboard, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_obj_add_event_cb(s_keyboard, keyboard_event, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_keyboard, keyboard_event, LV_EVENT_CANCEL, NULL);

    const char *launch_arg = app_shell_launch_arg();
    s_path[0] = '\0';
    s_dirty = false;
    if (launch_arg != NULL && launch_arg[0] != '\0') {
        if (!load_document(launch_arg)) {
            s_path[0] = '\0';
            s_dirty = false;
            s_loading = true;
            lv_textarea_set_text(s_textarea, "");
            s_loading = false;
            show_editor_error(STR_EDITOR_OPEN_FAILED);
        }
    } else {
        s_loading = true;
        lv_textarea_set_text(s_textarea, "");
        s_loading = false;
        update_status();
        apply_editor_font();
    }
    return root;
}
