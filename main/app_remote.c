#include "app_remote.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_settings.h"
#include "ssh_client.h"
#include "theme.h"
#include "ui_kit.h"
#include "ui_prompt.h"

#define REMOTE_PATH_MAX 512
#define REMOTE_FORM_FIELDS 4
#define CONSOLE_MAX_CHARS 12000
#define CONSOLE_KEEP_CHARS 8000

typedef bool (*remote_form_save_cb_t)(const char *const *values, int count,
                                      void *user_data);

static lv_obj_t *s_state_label;
static lv_obj_t *s_detail_label;
static lv_obj_t *s_connect_button;
static lv_obj_t *s_tab_buttons[2];
static lv_obj_t *s_console_page;
static lv_obj_t *s_sftp_page;
static lv_obj_t *s_console;
static lv_obj_t *s_run_button;
static lv_obj_t *s_clear_button;
static lv_obj_t *s_upload_button;
static lv_obj_t *s_download_button;

static lv_obj_t *s_form_overlay;
static lv_obj_t *s_form_fields[REMOTE_FORM_FIELDS];
static lv_obj_t *s_form_keyboard;
static lv_obj_t *s_form_error;
static int s_form_count;
static remote_form_save_cb_t s_form_save;
static void *s_form_user_data;

static bool s_ssh_available;
static int s_tab;
static char s_console_tail[CONSOLE_KEEP_CHARS + 1];

static char s_host[128];
static char s_username[64];
static uint16_t s_port = 22;
static char s_local_path[REMOTE_PATH_MAX] = "/sdcard/";
static char s_remote_path[REMOTE_PATH_MAX] = "/";

static void update_remote_ui(void);
static void update_tabs(void);
static void form_activate_field(lv_obj_t *field);

static void form_close(void)
{
    if (s_form_overlay != NULL) {
        lv_obj_delete(s_form_overlay);
        s_form_overlay = NULL;
    }
    memset(s_form_fields, 0, sizeof(s_form_fields));
    s_form_keyboard = NULL;
    s_form_error = NULL;
    s_form_count = 0;
    s_form_save = NULL;
    s_form_user_data = NULL;
}

static void form_save_values(void)
{
    if (s_form_save == NULL) {
        form_close();
        return;
    }
    const char *values[REMOTE_FORM_FIELDS] = {0};
    for (int i = 0; i < s_form_count; ++i) {
        values[i] = lv_textarea_get_text(s_form_fields[i]);
    }
    if (s_form_save(values, s_form_count, s_form_user_data)) {
        form_close();
    } else if (s_form_error != NULL) {
        lv_obj_set_hidden(s_form_error, false);
    }
}

static void form_save_clicked(lv_event_t *event)
{
    (void)event;
    form_save_values();
}

static void form_cancel_clicked(lv_event_t *event)
{
    (void)event;
    form_close();
}

static void form_keyboard_event(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_READY) {
        form_save_values();
    } else if (code == LV_EVENT_CANCEL) {
        ui_keyboard_hide(s_form_keyboard);
    }
}

static void form_keyboard_show_clicked(lv_event_t *event)
{
    (void)event;
    int selected = -1;
    for (int i = 0; i < s_form_count; ++i) {
        if (s_form_fields[i] != NULL && lv_obj_has_state(s_form_fields[i], LV_STATE_FOCUSED)) {
            selected = i;
            break;
        }
    }
    if (selected < 0) {
        selected = 0;
    }
    if (s_form_count > 0) {
        form_activate_field(s_form_fields[selected]);
    }
}

static void form_activate_field(lv_obj_t *field)
{
    const theme_palette_t *theme = theme_palette();
    for (int i = 0; i < s_form_count; ++i) {
        lv_obj_t *candidate = s_form_fields[i];
        if (candidate == NULL) {
            continue;
        }
        lv_obj_remove_state(candidate, LV_STATE_FOCUSED);
        lv_obj_set_style_border_color(candidate, lv_color_hex(theme->border), LV_PART_MAIN);
        lv_obj_set_style_border_width(candidate, 1, LV_PART_MAIN);
    }
    if (field != NULL) {
        lv_obj_add_state(field, LV_STATE_FOCUSED);
        lv_obj_set_style_border_color(field, lv_color_hex(theme->accent), LV_PART_MAIN);
        lv_obj_set_style_border_width(field, 2, LV_PART_MAIN);
        ui_keyboard_show(s_form_keyboard, field);
    }
}

static void form_field_event(lv_event_t *event)
{
    lv_obj_t *field = (lv_obj_t *)lv_event_get_target(event);
    form_activate_field(field);
}

static void form_open(i18n_str_t title, i18n_str_t action,
                      const i18n_str_t *labels, const char *const *initial,
                      int count, int secret_index, remote_form_save_cb_t save,
                      void *user_data)
{
    form_close();
    if (count < 1 || count > REMOTE_FORM_FIELDS) {
        return;
    }
    s_form_save = save;
    s_form_user_data = user_data;
    s_form_count = count;

    s_form_overlay = ui_overlay_create(lv_layer_top());
    lv_obj_t *panel = ui_card(s_form_overlay);
    lv_obj_set_width(panel, 900);
    lv_obj_set_height(panel, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(panel, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(panel, 6, LV_PART_MAIN);
    lv_obj_set_scrollable(panel, false);
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);
    lv_obj_align(panel, LV_ALIGN_TOP_MID, 0, 8);

    ui_label_i18n(panel, title, 20, theme_palette()->text);
    for (int i = 0; i < count; ++i) {
        ui_label_i18n(panel, labels[i], 14, theme_palette()->muted);
        lv_obj_t *field = lv_textarea_create(panel);
        ui_style_textarea(field);
        lv_textarea_set_one_line(field, true);
        lv_textarea_set_max_length(field, 511);
        lv_textarea_set_text(field, initial[i]);
        lv_obj_set_width(field, LV_PCT(100));
        lv_obj_set_height(field, 42);
        lv_obj_set_style_text_font(field, ui_font(18), LV_PART_MAIN);
        lv_obj_set_style_pad_hor(field, 10, LV_PART_MAIN);
        if (i == secret_index) {
            lv_textarea_set_password_mode(field, true);
        }
        lv_obj_add_event_cb(field, form_field_event, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(field, form_field_event, LV_EVENT_FOCUSED, NULL);
        s_form_fields[i] = field;
    }

    s_form_error = ui_label_i18n(panel, STR_FILES_OP_FAILED, 14, theme_palette()->danger);
    lv_obj_set_hidden(s_form_error, true);

    lv_obj_t *buttons = lv_obj_create(panel);
    lv_obj_remove_style_all(buttons);
    lv_obj_set_width(buttons, LV_PCT(100));
    lv_obj_set_height(buttons, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(buttons, false);
    lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(buttons, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(buttons, 8, LV_PART_MAIN);
    ui_button_i18n(buttons, STR_FILES_CANCEL, 150, 42, UI_BUTTON_SECONDARY,
                   form_cancel_clicked, NULL);
    ui_button_icon(buttons, LV_SYMBOL_KEYBOARD, 42, 42, UI_BUTTON_SECONDARY,
                   form_keyboard_show_clicked, NULL);
    ui_button_i18n(buttons, action, 160, 42, UI_BUTTON_PRIMARY, form_save_clicked, NULL);

    s_form_keyboard = lv_keyboard_create(s_form_overlay);
    ui_style_keyboard(s_form_keyboard);
    lv_obj_set_size(s_form_keyboard, LV_PCT(100), 280);
    lv_obj_align(s_form_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_mode(s_form_keyboard, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_obj_add_event_cb(s_form_keyboard, form_keyboard_event, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_form_keyboard, form_keyboard_event, LV_EVENT_CANCEL, NULL);

    form_activate_field(s_form_fields[0]);
}

static bool connect_form_save(const char *const *values, int count, void *user_data)
{
    (void)user_data;
    if (count != 4 || !s_ssh_available || values[0] == NULL || values[2] == NULL ||
        values[3] == NULL || values[0][0] == '\0' || values[2][0] == '\0' ||
        strlen(values[0]) >= sizeof(s_host) || strlen(values[2]) >= sizeof(s_username) ||
        strlen(values[3]) >= 512) {
        return false;
    }
    char *end = NULL;
    long port = strtol(values[1], &end, 10);
    if (end == values[1] || *end != '\0' || port < 1 || port > 65535) {
        return false;
    }
    snprintf(s_host, sizeof(s_host), "%s", values[0]);
    snprintf(s_username, sizeof(s_username), "%s", values[2]);
    s_port = (uint16_t)port;
    app_settings_set_string("ssh_host", s_host);
    app_settings_set_string("ssh_user", s_username);
    app_settings_set_u32("ssh_port", s_port);
    return ssh_client_connect(values[0], (uint16_t)port, values[2], values[3]);
}

static bool upload_form_save(const char *const *values, int count, void *user_data)
{
    (void)user_data;
    if (count != 2 || ssh_client_state() != SSH_STATE_CONNECTED ||
        ssh_client_is_busy() || values[0] == NULL || values[1] == NULL ||
        values[0][0] == '\0' || values[1][0] == '\0' ||
        strlen(values[0]) >= sizeof(s_local_path) ||
        strlen(values[1]) >= sizeof(s_remote_path)) {
        return false;
    }
    snprintf(s_local_path, sizeof(s_local_path), "%s", values[0]);
    snprintf(s_remote_path, sizeof(s_remote_path), "%s", values[1]);
    return ssh_client_sftp_upload(values[0], values[1]);
}

static bool download_form_save(const char *const *values, int count, void *user_data)
{
    (void)user_data;
    if (count != 2 || ssh_client_state() != SSH_STATE_CONNECTED ||
        ssh_client_is_busy() || values[0] == NULL || values[1] == NULL ||
        values[0][0] == '\0' || values[1][0] == '\0' ||
        strlen(values[0]) >= sizeof(s_remote_path) ||
        strlen(values[1]) >= sizeof(s_local_path)) {
        return false;
    }
    snprintf(s_remote_path, sizeof(s_remote_path), "%s", values[0]);
    snprintf(s_local_path, sizeof(s_local_path), "%s", values[1]);
    return ssh_client_sftp_download(values[0], values[1]);
}

static bool command_prompt_save(const char *text, void *user_data)
{
    (void)user_data;
    if (text == NULL || text[0] == '\0') {
        return true;
    }
    if (!s_ssh_available || ssh_client_state() != SSH_STATE_CONNECTED ||
        ssh_client_is_busy()) {
        return false;
    }
    return ssh_client_exec(text);
}

static void connect_clicked(lv_event_t *event)
{
    (void)event;
    ssh_client_state_t state = ssh_client_state();
    if (state == SSH_STATE_CONNECTED || state == SSH_STATE_CONNECTING) {
        ssh_client_disconnect();
        return;
    }
    if (!s_ssh_available || ssh_client_is_busy()) {
        return;
    }
    const i18n_str_t labels[4] = {
        STR_REMOTE_HOST, STR_REMOTE_PORT, STR_REMOTE_USERNAME, STR_REMOTE_PASSWORD,
    };
    char port_text[8];
    snprintf(port_text, sizeof(port_text), "%u", (unsigned)s_port);
    const char *initial[4] = { s_host, port_text, s_username, "" };
    form_open(STR_REMOTE_CONNECTION, STR_REMOTE_CONNECT, labels, initial, 4, 3,
              connect_form_save, NULL);
}

static void run_clicked(lv_event_t *event)
{
    (void)event;
    if (s_ssh_available && ssh_client_state() == SSH_STATE_CONNECTED &&
        !ssh_client_is_busy()) {
        ui_prompt_open(STR_REMOTE_COMMAND, "", command_prompt_save, NULL);
    }
}

static void clear_clicked(lv_event_t *event)
{
    (void)event;
    ssh_client_clear_output();
    lv_textarea_set_text(s_console, "");
}

static void upload_clicked(lv_event_t *event)
{
    (void)event;
    if (!s_ssh_available || ssh_client_state() != SSH_STATE_CONNECTED ||
        ssh_client_is_busy()) {
        return;
    }
    const i18n_str_t labels[2] = { STR_REMOTE_LOCAL_PATH, STR_REMOTE_REMOTE_PATH };
    const char *initial[2] = { s_local_path, s_remote_path };
    form_open(STR_REMOTE_UPLOAD, STR_REMOTE_ACTION_START, labels, initial, 2, -1,
              upload_form_save, NULL);
}

static void download_clicked(lv_event_t *event)
{
    (void)event;
    if (!s_ssh_available || ssh_client_state() != SSH_STATE_CONNECTED ||
        ssh_client_is_busy()) {
        return;
    }
    const i18n_str_t labels[2] = { STR_REMOTE_REMOTE_PATH, STR_REMOTE_LOCAL_PATH };
    const char *initial[2] = { s_remote_path, s_local_path };
    form_open(STR_REMOTE_DOWNLOAD, STR_REMOTE_ACTION_START, labels, initial, 2, -1,
              download_form_save, NULL);
}

static void tab_clicked(lv_event_t *event)
{
    s_tab = (int)(intptr_t)lv_event_get_user_data(event);
    update_tabs();
}

static void update_tabs(void)
{
    if (s_console_page == NULL || s_sftp_page == NULL) {
        return;
    }
    lv_obj_set_hidden(s_console_page, s_tab != 0);
    lv_obj_set_hidden(s_sftp_page, s_tab != 1);
    const theme_palette_t *theme = theme_palette();
    for (int i = 0; i < 2; ++i) {
        lv_obj_t *button = s_tab_buttons[i];
        if (button == NULL) {
            continue;
        }
        bool active = i == s_tab;
        lv_obj_set_style_bg_color(button, lv_color_hex(active ? theme->accent : theme->panel),
                                  LV_PART_MAIN);
        lv_obj_set_style_border_color(button,
                                      lv_color_hex(active ? theme->accent : theme->border),
                                      LV_PART_MAIN);
        lv_obj_t *label = ui_button_label(button);
        if (label != NULL) {
            lv_obj_set_style_text_color(label,
                                        lv_color_hex(active ? theme->on_accent : theme->text),
                                        LV_PART_MAIN);
        }
    }
    if (s_tab == 0) {
        lv_obj_scroll_to_y(s_console, LV_COORD_MAX, LV_ANIM_OFF);
    }
}

static void trim_console(void)
{
    if (s_console == NULL) {
        return;
    }
    const char *text = lv_textarea_get_text(s_console);
    size_t length = strlen(text);
    if (length <= CONSOLE_MAX_CHARS) {
        return;
    }
    size_t start = length - CONSOLE_KEEP_CHARS;
    while (start < length && (((unsigned char)text[start] & 0xC0u) == 0x80u)) {
        start++;
    }
    size_t keep = length - start;
    if (keep >= sizeof(s_console_tail)) {
        keep = sizeof(s_console_tail) - 1;
    }
    memcpy(s_console_tail, text + start, keep);
    s_console_tail[keep] = '\0';
    lv_textarea_set_text(s_console, s_console_tail);
}

static void drain_output(void)
{
    if (s_console == NULL || !s_ssh_available) {
        return;
    }
    char buffer[1024];
    bool appended = false;
    for (int i = 0; i < 16; ++i) {
        size_t count = ssh_client_read_output(buffer, sizeof(buffer));
        if (count == 0) {
            break;
        }
        lv_textarea_set_cursor_pos(s_console, LV_TEXTAREA_CURSOR_LAST);
        lv_textarea_add_text(s_console, buffer);
        appended = true;
        if (count < sizeof(buffer) - 1) {
            break;
        }
    }
    if (appended) {
        trim_console();
        lv_obj_scroll_to_y(s_console, LV_COORD_MAX, LV_ANIM_OFF);
    }
}

static void update_remote_ui(void)
{
    if (s_state_label == NULL) {
        return;
    }
    const theme_palette_t *theme = theme_palette();
    ssh_client_state_t state = ssh_client_state();
    bool busy = ssh_client_is_busy();

    i18n_str_t state_text;
    uint32_t state_color;
    if (!s_ssh_available) {
        state_text = STR_REMOTE_UNAVAILABLE;
        state_color = theme->danger;
    } else {
        switch (state) {
        case SSH_STATE_CONNECTING:
            state_text = STR_REMOTE_CONNECTING;
            state_color = theme->warning;
            break;
        case SSH_STATE_CONNECTED:
            state_text = STR_REMOTE_CONNECTED;
            state_color = theme->success;
            break;
        case SSH_STATE_ERROR:
            state_text = STR_REMOTE_ERROR;
            state_color = theme->danger;
            break;
        default:
            state_text = STR_REMOTE_DISCONNECTED;
            state_color = theme->muted;
            break;
        }
    }
    ui_label_set_i18n(s_state_label, state_text);
    lv_obj_set_style_text_color(s_state_label, lv_color_hex(state_color), LV_PART_MAIN);

    i18n_str_t connect_text;
    if (state == SSH_STATE_CONNECTING) {
        connect_text = STR_REMOTE_CONNECTING;
    } else if (state == SSH_STATE_CONNECTED) {
        connect_text = STR_REMOTE_DISCONNECT;
    } else {
        connect_text = STR_REMOTE_CONNECT;
    }
    ui_button_set_text_i18n(s_connect_button, connect_text);
    ui_button_set_enabled(s_connect_button,
                          s_ssh_available && !busy && state != SSH_STATE_CONNECTING);

    char status[192];
    ssh_client_get_status(status, sizeof(status));
    if (!s_ssh_available) {
        snprintf(status, sizeof(status), "%s", i18n(STR_REMOTE_UNAVAILABLE));
    }
    ui_label_set_text(s_detail_label, status);

    bool connected = s_ssh_available && state == SSH_STATE_CONNECTED && !busy;
    ui_button_set_enabled(s_run_button, connected);
    ui_button_set_enabled(s_upload_button, connected);
    ui_button_set_enabled(s_download_button, connected);
    ui_button_set_enabled(s_clear_button, s_console != NULL);
}

static lv_obj_t *make_top_bar(lv_obj_t *root)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *bar = lv_obj_create(root);
    lv_obj_remove_style_all(bar);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, 42);
    lv_obj_set_scrollable(bar, false);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bar, 10, LV_PART_MAIN);
    s_state_label = ui_label(bar, "", 18, theme->muted);
    lv_obj_t *spacer = lv_obj_create(bar);
    lv_obj_remove_style_all(spacer);
    lv_obj_set_size(spacer, 1, 1);
    lv_obj_set_flex_grow(spacer, 1);
    s_connect_button = ui_button_i18n(bar, STR_REMOTE_CONNECT, 170, 40, UI_BUTTON_PRIMARY,
                                     connect_clicked, NULL);
    return bar;
}

static void make_tab_bar(lv_obj_t *root)
{
    lv_obj_t *bar = lv_obj_create(root);
    lv_obj_remove_style_all(bar);
    lv_obj_set_width(bar, LV_PCT(100));
    lv_obj_set_height(bar, 40);
    lv_obj_set_scrollable(bar, false);
    lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(bar, 8, LV_PART_MAIN);
    s_tab_buttons[0] = ui_button_i18n(bar, STR_REMOTE_CONSOLE, 150, 38, UI_BUTTON_SECONDARY,
                                      tab_clicked, (void *)(intptr_t)0);
    s_tab_buttons[1] = ui_button_i18n(bar, STR_REMOTE_SFTP, 150, 38, UI_BUTTON_SECONDARY,
                                      tab_clicked, (void *)(intptr_t)1);
}

static void make_console_page(lv_obj_t *root)
{
    s_console_page = lv_obj_create(root);
    lv_obj_remove_style_all(s_console_page);
    lv_obj_set_width(s_console_page, LV_PCT(100));
    lv_obj_set_flex_grow(s_console_page, 1);
    lv_obj_set_scrollable(s_console_page, false);
    lv_obj_set_flex_flow(s_console_page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_console_page, 8, LV_PART_MAIN);

    s_console = lv_textarea_create(s_console_page);
    ui_style_textarea(s_console);
    lv_obj_set_width(s_console, LV_PCT(100));
    lv_obj_set_flex_grow(s_console, 1);
    lv_obj_set_click_focusable(s_console, false);
    lv_obj_set_style_text_font(s_console, ui_font(16), LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_console, 10, LV_PART_MAIN);

    lv_obj_t *buttons = lv_obj_create(s_console_page);
    lv_obj_remove_style_all(buttons);
    lv_obj_set_width(buttons, LV_PCT(100));
    lv_obj_set_height(buttons, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(buttons, false);
    lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(buttons, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(buttons, 8, LV_PART_MAIN);
    s_run_button = ui_button_i18n(buttons, STR_REMOTE_RUN, 170, 42, UI_BUTTON_PRIMARY,
                                  run_clicked, NULL);
    s_clear_button = ui_button_i18n(buttons, STR_REMOTE_CLEAR, 150, 42, UI_BUTTON_SECONDARY,
                                    clear_clicked, NULL);
}

static void make_sftp_page(lv_obj_t *root)
{
    const theme_palette_t *theme = theme_palette();
    s_sftp_page = lv_obj_create(root);
    lv_obj_remove_style_all(s_sftp_page);
    lv_obj_set_width(s_sftp_page, LV_PCT(100));
    lv_obj_set_flex_grow(s_sftp_page, 1);
    lv_obj_set_scrollable(s_sftp_page, false);
    lv_obj_set_flex_flow(s_sftp_page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_sftp_page, 12, LV_PART_MAIN);

    lv_obj_t *card = ui_card(s_sftp_page);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(card, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(card, 10, LV_PART_MAIN);

    lv_obj_t *info = ui_label_i18n(card, STR_REMOTE_SFTP_INFO, 16, theme->muted);
    lv_obj_set_width(info, LV_PCT(100));
    lv_label_set_long_mode(info, LV_LABEL_LONG_WRAP);

    lv_obj_t *buttons = lv_obj_create(card);
    lv_obj_remove_style_all(buttons);
    lv_obj_set_width(buttons, LV_PCT(100));
    lv_obj_set_height(buttons, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(buttons, false);
    lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(buttons, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(buttons, 10, LV_PART_MAIN);
    s_upload_button = ui_button_i18n(buttons, STR_REMOTE_UPLOAD, 180, 44, UI_BUTTON_PRIMARY,
                                     upload_clicked, NULL);
    s_download_button = ui_button_i18n(buttons, STR_REMOTE_DOWNLOAD, 190, 44,
                                       UI_BUTTON_SECONDARY, download_clicked, NULL);
}

lv_obj_t *app_remote_create(lv_obj_t *parent)
{
    form_close();
    ui_prompt_close();
    s_state_label = NULL;
    s_detail_label = NULL;
    s_connect_button = NULL;
    s_tab_buttons[0] = NULL;
    s_tab_buttons[1] = NULL;
    s_console_page = NULL;
    s_sftp_page = NULL;
    s_console = NULL;
    s_run_button = NULL;
    s_clear_button = NULL;
    s_upload_button = NULL;
    s_download_button = NULL;
    s_ssh_available = ssh_client_init();
    if (s_ssh_available) {
        ssh_client_clear_output();
    }
    if (s_host[0] == '\0') {
        app_settings_get_string("ssh_host", s_host, sizeof(s_host));
    }
    if (s_username[0] == '\0') {
        app_settings_get_string("ssh_user", s_username, sizeof(s_username));
    }
    uint32_t saved_port = app_settings_get_u32_or("ssh_port", s_port);
    if (saved_port >= 1 && saved_port <= 65535) {
        s_port = (uint16_t)saved_port;
    }
    s_tab = 0;

    lv_obj_t *root = lv_obj_create(parent);
    ui_apply_screen(root);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_scrollable(root, false);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);

    make_top_bar(root);
    s_detail_label = ui_label(root, "", 14, theme_palette()->muted);
    lv_obj_set_width(s_detail_label, LV_PCT(100));
    lv_label_set_long_mode(s_detail_label, LV_LABEL_LONG_DOT);
    make_tab_bar(root);
    make_console_page(root);
    make_sftp_page(root);

    update_tabs();
    update_remote_ui();
    return root;
}

void app_remote_tick(void)
{
    drain_output();
    update_remote_ui();
}

void app_remote_close(void)
{
    form_close();
    ui_prompt_close();
    if (s_ssh_available) {
        ssh_client_disconnect();
    }
    s_state_label = NULL;
    s_detail_label = NULL;
    s_connect_button = NULL;
    s_tab_buttons[0] = NULL;
    s_tab_buttons[1] = NULL;
    s_console_page = NULL;
    s_sftp_page = NULL;
    s_console = NULL;
    s_run_button = NULL;
    s_clear_button = NULL;
    s_upload_button = NULL;
    s_download_button = NULL;
}
