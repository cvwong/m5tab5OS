#include "app_files.h"

#include <dirent.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "app.h"
#include "app_shell.h"
#include "storage.h"
#include "theme.h"
#include "ui_kit.h"

#define FILE_PATH_MAX 512
#define FILE_NAME_MAX 256
#define FILE_MAX_ENTRIES 128
#define FILE_ROWS_PER_PAGE 10

typedef struct {
    char name[FILE_NAME_MAX];
    bool is_dir;
    uint32_t size;
} file_entry_t;

typedef enum {
    VOLUME_SD = 0,
    VOLUME_USB,
} volume_t;

static file_entry_t s_entries[FILE_MAX_ENTRIES];
static size_t s_entry_count;
static size_t s_page;
static char s_cwd[FILE_PATH_MAX];
static volume_t s_volume;
static bool s_last_mounted;

static lv_obj_t *s_path_label;
static lv_obj_t *s_list;
static lv_obj_t *s_page_label;
static lv_obj_t *s_prev_button;
static lv_obj_t *s_next_button;
static lv_obj_t *s_up_button;
static lv_obj_t *s_new_folder_button;
static lv_obj_t *s_sd_button;
static lv_obj_t *s_usb_button;

static lv_obj_t *s_modal;
static lv_obj_t *s_modal_error;
static bool s_input_is_new_folder;
static lv_obj_t *s_input_textarea;
static lv_obj_t *s_input_keyboard;

static char s_selected_path[FILE_PATH_MAX];
static char s_selected_name[FILE_NAME_MAX];
static bool s_selected_is_dir;

static const char *volume_root(void)
{
    return s_volume == VOLUME_USB ? STORAGE_USB_ROOT : STORAGE_SD_ROOT;
}

static bool volume_mounted(void)
{
    return s_volume == VOLUME_USB ? storage_usb_mounted() : storage_sd_mounted();
}

static i18n_str_t volume_name(void)
{
    return s_volume == VOLUME_USB ? STR_USB_DRIVE : STR_SD_CARD;
}

static i18n_str_t volume_missing_text(void)
{
    return s_volume == VOLUME_USB ? STR_FILES_USB_MOUNT_MISSING : STR_FILES_MOUNT_MISSING;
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
        ui_label_set_text(s_path_label, relative[0] ? relative : i18n(volume_name()));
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
        bool active = (int)s_volume == i;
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

static void close_modal(void)
{
    if (s_modal != NULL) {
        lv_obj_delete(s_modal);
        s_modal = NULL;
    }
    s_modal_error = NULL;
    s_input_textarea = NULL;
    s_input_keyboard = NULL;
}

static bool make_path(const char *name, char *out, size_t out_size)
{
    size_t cwd_length = strlen(s_cwd);
    size_t name_length = strlen(name);
    if (cwd_length + 1 + name_length >= out_size) {
        if (out_size > 0) {
            out[0] = '\0';
        }
        return false;
    }
    memcpy(out, s_cwd, cwd_length);
    out[cwd_length] = '/';
    memcpy(out + cwd_length + 1, name, name_length + 1);
    return true;
}

static int entry_compare(const void *left, const void *right)
{
    const file_entry_t *a = (const file_entry_t *)left;
    const file_entry_t *b = (const file_entry_t *)right;
    if (a->is_dir != b->is_dir) {
        return a->is_dir ? -1 : 1;
    }
    return strcasecmp(a->name, b->name);
}

static void scan_directory(void)
{
    s_entry_count = 0;
    if (!volume_mounted()) {
        return;
    }

    DIR *dir = opendir(s_cwd);
    if (dir == NULL) {
        return;
    }

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL && s_entry_count < FILE_MAX_ENTRIES) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
            continue;
        }

        char path[FILE_PATH_MAX];
        if (!make_path(entry->d_name, path, sizeof(path))) {
            continue;
        }
        struct stat info;
        if (stat(path, &info) != 0) {
            continue;
        }

        file_entry_t *item = &s_entries[s_entry_count++];
        snprintf(item->name, sizeof(item->name), "%s", entry->d_name);
        item->is_dir = S_ISDIR(info.st_mode);
        item->size = item->is_dir ? 0 : (uint32_t)info.st_size;
    }
    closedir(dir);
    qsort(s_entries, s_entry_count, sizeof(s_entries[0]), entry_compare);
}

static void format_size(uint32_t size, char *out, size_t out_size)
{
    if (size < 1024) {
        snprintf(out, out_size, "%" PRIu32 " B", size);
    } else if (size < 1024u * 1024u) {
        snprintf(out, out_size, "%.1f KB", (double)size / 1024.0);
    } else {
        snprintf(out, out_size, "%.1f MB", (double)size / (1024.0 * 1024.0));
    }
}

static void open_action_modal(size_t index);
static void open_input_modal(i18n_str_t title, const char *initial, bool new_folder);
static void open_delete_modal(void);
static void refresh_directory(void);
static void deferred_refresh(void *arg);

static void row_clicked(lv_event_t *event)
{
    size_t index = (size_t)(intptr_t)lv_event_get_user_data(event);
    if (index >= s_entry_count) {
        return;
    }

    file_entry_t *entry = &s_entries[index];
    char path[FILE_PATH_MAX];
    if (!make_path(entry->name, path, sizeof(path))) {
        return;
    }
    if (entry->is_dir) {
        snprintf(s_cwd, sizeof(s_cwd), "%s", path);
        s_page = 0;
        s_entry_count = 0;
        if (s_path_label != NULL) {
            update_path_label();
        }
        lv_async_call(deferred_refresh, NULL);
    } else {
        open_action_modal(index);
    }
}

static void edit_clicked(lv_event_t *event)
{
    size_t index = (size_t)(intptr_t)lv_event_get_user_data(event);
    if (index < s_entry_count) {
        open_action_modal(index);
    }
}

static void rebuild_list(void)
{
    if (s_list == NULL) {
        return;
    }
    lv_obj_clean(s_list);

    if (!volume_mounted()) {
        lv_obj_t *message = ui_label_i18n(s_list, volume_missing_text(), 16,
                                          theme_palette()->muted);
        lv_obj_set_width(message, LV_PCT(100));
        lv_obj_set_style_text_align(message, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_margin_top(message, 80, LV_PART_MAIN);
        if (s_page_label != NULL) {
            lv_label_set_text(s_page_label, "");
        }
        if (s_prev_button != NULL) {
            ui_button_set_enabled(s_prev_button, false);
        }
        if (s_next_button != NULL) {
            ui_button_set_enabled(s_next_button, false);
        }
        if (s_new_folder_button != NULL) {
            ui_button_set_enabled(s_new_folder_button, false);
        }
        if (s_up_button != NULL) {
            ui_button_set_enabled(s_up_button, false);
        }
        return;
    }

    size_t pages = (s_entry_count + FILE_ROWS_PER_PAGE - 1) / FILE_ROWS_PER_PAGE;
    if (pages == 0) {
        pages = 1;
    }
    if (s_page >= pages) {
        s_page = pages - 1;
    }

    if (s_entry_count == 0) {
        lv_obj_t *message = ui_label_i18n(s_list, STR_FILES_EMPTY, 16, theme_palette()->muted);
        lv_obj_set_width(message, LV_PCT(100));
        lv_obj_set_style_text_align(message, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_margin_top(message, 80, LV_PART_MAIN);
    }

    const theme_palette_t *theme = theme_palette();
    size_t first = s_page * FILE_ROWS_PER_PAGE;
    size_t last = first + FILE_ROWS_PER_PAGE;
    if (last > s_entry_count) {
        last = s_entry_count;
    }

    for (size_t i = first; i < last; ++i) {
        file_entry_t *entry = &s_entries[i];
        lv_obj_t *row = lv_obj_create(s_list);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), 50);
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
        lv_obj_add_event_cb(row, row_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        ui_icon(row, entry->is_dir ? LV_SYMBOL_DIRECTORY : LV_SYMBOL_FILE, 20,
                entry->is_dir ? theme->warning : theme->muted);

        lv_obj_t *name = ui_label(row, entry->name, 16, theme->text);
        lv_obj_set_width(name, 760);
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);

        char size_text[24];
        if (entry->is_dir) {
            snprintf(size_text, sizeof(size_text), "%s", i18n(STR_FILES_FOLDER));
        } else {
            format_size(entry->size, size_text, sizeof(size_text));
        }
        lv_obj_t *size = ui_label(row, size_text, 14, theme->muted);
        lv_obj_set_width(size, 100);
        lv_obj_set_style_text_align(size, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);

        lv_obj_t *edit = ui_button_icon(row, LV_SYMBOL_EDIT, 36, 36, UI_BUTTON_GHOST,
                                        edit_clicked, (void *)(intptr_t)i);
        (void)edit;
        lv_obj_set_style_pad_hor(edit, 0, LV_PART_MAIN);
    }

    if (s_page_label != NULL) {
        char page_text[24];
        snprintf(page_text, sizeof(page_text), "%u / %u", (unsigned)(s_page + 1),
                 (unsigned)pages);
        lv_label_set_text(s_page_label, page_text);
    }
    if (s_prev_button != NULL) {
        ui_button_set_enabled(s_prev_button, s_page > 0);
    }
    if (s_next_button != NULL) {
        ui_button_set_enabled(s_next_button, s_page + 1 < pages);
    }
    if (s_new_folder_button != NULL) {
        ui_button_set_enabled(s_new_folder_button, true);
    }
    if (s_up_button != NULL) {
        ui_button_set_enabled(s_up_button, strcmp(s_cwd, volume_root()) != 0);
    }
}

static void refresh_directory(void)
{
    scan_directory();
    rebuild_list();
}

static void deferred_refresh(void *arg)
{
    (void)arg;
    refresh_directory();
}

static void navigate_up(void)
{
    const char *root = volume_root();
    if (strcmp(s_cwd, root) == 0) {
        return;
    }
    char *slash = strrchr(s_cwd, '/');
    if (slash == NULL || slash == s_cwd) {
        return;
    }
    *slash = '\0';
    if (strlen(s_cwd) < strlen(root)) {
        snprintf(s_cwd, sizeof(s_cwd), "%s", root);
    }
    s_page = 0;
    update_path_label();
    refresh_directory();
}

static void switch_volume(volume_t volume)
{
    if (s_volume == volume) {
        return;
    }
    s_volume = volume;
    snprintf(s_cwd, sizeof(s_cwd), "%s", volume_root());
    s_page = 0;
    s_last_mounted = volume_mounted();
    update_path_label();
    update_volume_buttons();
    refresh_directory();
}

static void sd_clicked(lv_event_t *event)
{
    (void)event;
    switch_volume(VOLUME_SD);
}

static void usb_clicked(lv_event_t *event)
{
    (void)event;
    switch_volume(VOLUME_USB);
}

static void up_clicked(lv_event_t *event)
{
    (void)event;
    navigate_up();
}

static void refresh_clicked(lv_event_t *event)
{
    (void)event;
    refresh_directory();
}

static void previous_clicked(lv_event_t *event)
{
    (void)event;
    if (s_page > 0) {
        s_page--;
        rebuild_list();
    }
}

static void next_clicked(lv_event_t *event)
{
    (void)event;
    size_t pages = (s_entry_count + FILE_ROWS_PER_PAGE - 1) / FILE_ROWS_PER_PAGE;
    if (pages == 0) {
        pages = 1;
    }
    if (s_page + 1 < pages) {
        s_page++;
        rebuild_list();
    }
}

static void save_input(void)
{
    if (s_input_textarea == NULL) {
        return;
    }
    const char *name = lv_textarea_get_text(s_input_textarea);
    if (name == NULL || name[0] == '\0' || strcmp(name, ".") == 0 || strcmp(name, "..") == 0 ||
        strchr(name, '/') != NULL || strlen(name) >= FILE_NAME_MAX) {
        if (s_modal_error != NULL) {
            ui_label_set_i18n(s_modal_error, STR_FILES_OP_FAILED);
            lv_obj_set_hidden(s_modal_error, false);
        }
        return;
    }

    char target[FILE_PATH_MAX];
    if (!make_path(name, target, sizeof(target))) {
        if (s_modal_error != NULL) {
            ui_label_set_i18n(s_modal_error, STR_FILES_OP_FAILED);
            lv_obj_set_hidden(s_modal_error, false);
        }
        return;
    }
    int result;
    if (s_input_is_new_folder) {
        result = mkdir(target, 0777);
    } else {
        if (strcmp(name, s_selected_name) == 0) {
            close_modal();
            return;
        }
        result = rename(s_selected_path, target);
    }

    if (result != 0) {
        if (s_modal_error != NULL) {
            ui_label_set_i18n(s_modal_error, STR_FILES_OP_FAILED);
            lv_obj_set_hidden(s_modal_error, false);
        }
        return;
    }
    close_modal();
    refresh_directory();
}

static void input_keyboard_event(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_READY) {
        save_input();
    } else if (code == LV_EVENT_CANCEL) {
        ui_keyboard_hide(s_input_keyboard);
    }
}

static void input_keyboard_show_clicked(lv_event_t *event)
{
    (void)event;
    ui_keyboard_show(s_input_keyboard, s_input_textarea);
}

static void input_save_clicked(lv_event_t *event)
{
    (void)event;
    save_input();
}

static void input_cancel_clicked(lv_event_t *event)
{
    (void)event;
    close_modal();
}

static void open_input_modal(i18n_str_t title, const char *initial, bool new_folder)
{
    close_modal();
    s_input_is_new_folder = new_folder;

    s_modal = ui_overlay_create(lv_layer_top());
    lv_obj_t *panel = ui_modal_panel(s_modal, 840, 240);
    lv_obj_align(panel, LV_ALIGN_TOP_MID, 0, 24);

    lv_obj_t *title_label = ui_label_i18n(panel, title, 20, theme_palette()->text);
    lv_obj_set_pos(title_label, 30, 18);

    s_input_textarea = lv_textarea_create(panel);
    ui_style_textarea(s_input_textarea);
    lv_textarea_set_one_line(s_input_textarea, true);
    lv_textarea_set_max_length(s_input_textarea, FILE_NAME_MAX - 1);
    lv_textarea_set_text(s_input_textarea, initial != NULL ? initial : "");
    lv_obj_set_size(s_input_textarea, 780, 56);
    lv_obj_set_pos(s_input_textarea, 30, 64);
    lv_obj_set_style_text_font(s_input_textarea, ui_font(20), LV_PART_MAIN);
    lv_obj_add_event_cb(s_input_textarea, input_keyboard_show_clicked, LV_EVENT_CLICKED, NULL);

    s_modal_error = ui_label(panel, "", 14, theme_palette()->danger);
    lv_obj_set_pos(s_modal_error, 30, 128);
    lv_obj_set_hidden(s_modal_error, true);

    lv_obj_t *cancel = ui_button_i18n(panel, STR_FILES_CANCEL, 160, 48,
                                      UI_BUTTON_SECONDARY, input_cancel_clicked, NULL);
    lv_obj_set_pos(cancel, 460, 174);
    lv_obj_t *save = ui_button_i18n(panel, STR_SAVE, 170, 48, UI_BUTTON_PRIMARY,
                                    input_save_clicked, NULL);
    lv_obj_set_pos(save, 640, 174);
    lv_obj_t *keyboard_button =
        ui_button_icon(panel, LV_SYMBOL_KEYBOARD, 48, 48, UI_BUTTON_SECONDARY,
                       input_keyboard_show_clicked, NULL);
    lv_obj_set_pos(keyboard_button, 30, 174);

    lv_obj_t *keyboard = lv_keyboard_create(s_modal);
    s_input_keyboard = keyboard;
    ui_style_keyboard(keyboard);
    lv_obj_set_size(keyboard, LV_PCT(100), 330);
    lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(keyboard, s_input_textarea);
    lv_keyboard_set_mode(keyboard, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_obj_add_event_cb(keyboard, input_keyboard_event, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(keyboard, input_keyboard_event, LV_EVENT_CANCEL, NULL);
    ui_keyboard_bind(keyboard, s_input_textarea);
}

static void delete_confirm_clicked(lv_event_t *event)
{
    (void)event;
    int result = s_selected_is_dir ? rmdir(s_selected_path) : remove(s_selected_path);
    if (result != 0) {
        if (s_modal_error != NULL) {
            ui_label_set_i18n(s_modal_error, STR_FILES_OP_FAILED);
            lv_obj_set_hidden(s_modal_error, false);
        }
        return;
    }
    close_modal();
    refresh_directory();
}

static void delete_cancel_clicked(lv_event_t *event)
{
    (void)event;
    close_modal();
}

static void open_delete_modal(void)
{
    close_modal();
    s_modal = ui_overlay_create(lv_layer_top());
    lv_obj_t *panel = ui_modal_panel(s_modal, 560, 280);

    lv_obj_t *title = ui_label_i18n(panel, STR_FILES_DELETE, 20, theme_palette()->text);
    lv_obj_set_pos(title, 30, 24);

    lv_obj_t *name = ui_label(panel, s_selected_name, 16, theme_palette()->text);
    lv_obj_set_width(name, 500);
    lv_obj_set_pos(name, 30, 66);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);

    lv_obj_t *confirm = ui_label_i18n(panel, STR_FILES_DELETE_CONFIRM, 16,
                                      theme_palette()->muted);
    lv_obj_set_pos(confirm, 30, 100);

    s_modal_error = ui_label(panel, "", 14, theme_palette()->danger);
    lv_obj_set_pos(s_modal_error, 30, 140);
    lv_obj_set_hidden(s_modal_error, true);

    lv_obj_t *cancel = ui_button_i18n(panel, STR_FILES_CANCEL, 160, 48,
                                      UI_BUTTON_SECONDARY, delete_cancel_clicked, NULL);
    lv_obj_set_pos(cancel, 170, 200);
    lv_obj_t *remove_button = ui_button_i18n(panel, STR_FILES_DELETE, 170, 48,
                                             UI_BUTTON_DANGER, delete_confirm_clicked, NULL);
    lv_obj_set_pos(remove_button, 350, 200);
}

static void action_open_editor(lv_event_t *event)
{
    (void)event;
    char path[FILE_PATH_MAX];
    snprintf(path, sizeof(path), "%s", s_selected_path);
    close_modal();
    app_shell_open_with_arg(APP_ID_EDITOR, path);
}

static void action_rename(lv_event_t *event)
{
    (void)event;
    char name[FILE_NAME_MAX];
    snprintf(name, sizeof(name), "%s", s_selected_name);
    close_modal();
    open_input_modal(STR_FILES_RENAME, name, false);
}

static void action_delete(lv_event_t *event)
{
    (void)event;
    close_modal();
    open_delete_modal();
}

static void action_close(lv_event_t *event)
{
    (void)event;
    close_modal();
}

static void open_action_modal(size_t index)
{
    if (index >= s_entry_count) {
        return;
    }
    file_entry_t *entry = &s_entries[index];
    if (!make_path(entry->name, s_selected_path, sizeof(s_selected_path))) {
        return;
    }
    snprintf(s_selected_name, sizeof(s_selected_name), "%s", entry->name);
    s_selected_is_dir = entry->is_dir;
    close_modal();

    s_modal = ui_overlay_create(lv_layer_top());
    lv_obj_t *panel = ui_modal_panel(s_modal, 620, entry->is_dir ? 330 : 390);

    lv_obj_t *title = ui_label(panel, s_selected_name, 20, theme_palette()->text);
    lv_obj_set_width(title, 560);
    lv_obj_set_pos(title, 30, 24);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);

    char info[32];
    if (entry->is_dir) {
        snprintf(info, sizeof(info), "%s", i18n(STR_FILES_FOLDER));
    } else {
        format_size(entry->size, info, sizeof(info));
    }
    lv_obj_t *details = ui_label(panel, info, 14, theme_palette()->muted);
    lv_obj_set_pos(details, 30, 66);

    int y = 108;
    if (!entry->is_dir) {
        lv_obj_t *open = ui_button_i18n(panel, STR_FILES_OPEN_EDITOR, 400, 48,
                                        UI_BUTTON_PRIMARY, action_open_editor, NULL);
        lv_obj_set_pos(open, 110, y);
        y += 56;
    }
    lv_obj_t *rename_button = ui_button_i18n(panel, STR_FILES_RENAME, 400, 48,
                                             UI_BUTTON_SECONDARY, action_rename, NULL);
    lv_obj_set_pos(rename_button, 110, y);
    y += 56;
    lv_obj_t *delete_button = ui_button_i18n(panel, STR_FILES_DELETE, 400, 48,
                                             UI_BUTTON_DANGER, action_delete, NULL);
    lv_obj_set_pos(delete_button, 110, y);
    y += 56;
    lv_obj_t *close = ui_button_i18n(panel, STR_CLOSE, 400, 48, UI_BUTTON_SECONDARY,
                                     action_close, NULL);
    lv_obj_set_pos(close, 110, y);
}

static void new_folder_clicked(lv_event_t *event)
{
    (void)event;
    open_input_modal(STR_FILES_NEW_FOLDER, "", true);
}

void app_files_close(void)
{
    close_modal();
}

void app_files_tick(void)
{
    bool mounted = volume_mounted();
    if (mounted != s_last_mounted) {
        s_last_mounted = mounted;
        refresh_directory();
    }
}

lv_obj_t *app_files_create(lv_obj_t *parent)
{
    const theme_palette_t *theme = theme_palette();
    close_modal();
    s_page = 0;
    snprintf(s_cwd, sizeof(s_cwd), "%s", volume_root());
    s_last_mounted = volume_mounted();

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

    s_up_button = ui_button_icon(toolbar, LV_SYMBOL_UP, 44, 44, UI_BUTTON_SECONDARY,
                                 up_clicked, NULL);
    s_sd_button = ui_button_icon(toolbar, LV_SYMBOL_SD_CARD, 40, 44, UI_BUTTON_GHOST,
                                 sd_clicked, NULL);
    s_usb_button = ui_button_icon(toolbar, LV_SYMBOL_USB, 40, 44, UI_BUTTON_GHOST,
                                  usb_clicked, NULL);
    s_path_label = ui_label(toolbar, "", 16, theme->muted);
    lv_obj_set_width(s_path_label, 760);
    lv_label_set_long_mode(s_path_label, LV_LABEL_LONG_DOT);

    lv_obj_t *refresh = ui_button_icon(toolbar, LV_SYMBOL_REFRESH, 44, 44, UI_BUTTON_SECONDARY,
                                       refresh_clicked, NULL);
    (void)refresh;
    s_new_folder_button = ui_button_i18n(toolbar, STR_FILES_NEW_FOLDER, 170, 44,
                                         UI_BUTTON_PRIMARY, new_folder_clicked, NULL);

    s_list = lv_obj_create(root);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_width(s_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_list, 1);
    lv_obj_set_scrollable(s_list, false);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_list, 4, LV_PART_MAIN);

    lv_obj_t *pager = lv_obj_create(root);
    lv_obj_remove_style_all(pager);
    lv_obj_set_width(pager, LV_PCT(100));
    lv_obj_set_height(pager, 36);
    lv_obj_set_scrollable(pager, false);
    lv_obj_set_flex_flow(pager, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(pager, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    s_prev_button = ui_button_icon(pager, LV_SYMBOL_LEFT, 40, 36, UI_BUTTON_SECONDARY,
                                   previous_clicked, NULL);
    s_page_label = ui_label(pager, "", 14, theme->muted);
    s_next_button = ui_button_icon(pager, LV_SYMBOL_RIGHT, 40, 36, UI_BUTTON_SECONDARY,
                                   next_clicked, NULL);

    update_path_label();
    update_volume_buttons();
    scan_directory();
    rebuild_list();
    return root;
}
