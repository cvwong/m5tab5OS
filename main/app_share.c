#include "app_share.h"

#include <stdio.h>

#include "i18n.h"
#include "share_service.h"
#include "storage.h"
#include "theme.h"
#include "ui_kit.h"
#include "wifi_manager.h"

static lv_obj_t *s_status;
static lv_obj_t *s_url;
static lv_obj_t *s_toggle;
static lv_obj_t *s_error;
static lv_obj_t *s_credentials;
static lv_obj_t *s_username;
static lv_obj_t *s_password;

static void update_view(void)
{
    if (s_status == NULL) {
        return;
    }
    const theme_palette_t *theme = theme_palette();
    bool running = share_service_is_running();
    bool connected = wifi_manager_is_connected();

    ui_label_set_i18n(s_status, running ? STR_SHARE_RUNNING : STR_SHARE_STOPPED);
    lv_obj_set_style_text_color(s_status, lv_color_hex(running ? theme->success : theme->muted),
                                LV_PART_MAIN);
    ui_button_set_text_i18n(s_toggle, running ? STR_SHARE_STOP : STR_SHARE_START);
    ui_button_set_enabled(s_toggle, running || connected);

    if (running) {
        wifi_manager_status_t wifi;
        wifi_manager_get_status(&wifi);
        if (connected && wifi.ip[0]) {
            char url[48];
            snprintf(url, sizeof(url), "http://%s/", wifi.ip);
            ui_label_set_text(s_url, url);
        } else {
            ui_label_set_i18n(s_url, STR_SHARE_NEED_WIFI);
        }
        lv_obj_set_style_text_color(
            s_url, lv_color_hex(connected ? theme->accent : theme->warning), LV_PART_MAIN);

        if (s_credentials != NULL) {
            char username[64];
            char password[64];
            snprintf(username, sizeof(username), "%s: %s", i18n(STR_SHARE_USERNAME),
                     share_service_username());
            snprintf(password, sizeof(password), "%s: %s", i18n(STR_SHARE_PASSWORD),
                     share_service_password());
            ui_label_set_text(s_username, username);
            ui_label_set_text(s_password, password);
            lv_obj_set_hidden(s_credentials, false);
        }
    } else {
        ui_label_set_i18n(s_url, connected ? STR_SHARE_NOT_STARTED : STR_SHARE_NEED_WIFI);
        lv_obj_set_style_text_color(s_url, lv_color_hex(theme->muted), LV_PART_MAIN);
        if (s_credentials != NULL) {
            lv_obj_set_hidden(s_credentials, true);
        }
    }
}

static void toggle_clicked(lv_event_t *event)
{
    (void)event;
    if (share_service_is_running()) {
        share_service_stop();
        lv_obj_set_hidden(s_error, true);
    } else {
        esp_err_t err = share_service_start();
        if (err != ESP_OK) {
            ui_label_set_i18n(s_error, STR_SHARE_FAILED);
            lv_obj_set_hidden(s_error, false);
        } else {
            lv_obj_set_hidden(s_error, true);
        }
    }
    update_view();
}

void app_share_tick(void)
{
    update_view();
}

lv_obj_t *app_share_create(lv_obj_t *parent)
{
    const theme_palette_t *theme = theme_palette();
    s_status = NULL;
    s_url = NULL;
    s_toggle = NULL;
    s_error = NULL;
    s_credentials = NULL;
    s_username = NULL;
    s_password = NULL;

    lv_obj_t *root = lv_obj_create(parent);
    ui_apply_screen(root);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 22, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 14, LV_PART_MAIN);

    lv_obj_t *card = ui_card(root);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 14, LV_PART_MAIN);

    ui_label_i18n(card, STR_SHARE_TITLE, 20, theme->text);

    lv_obj_t *status_row = lv_obj_create(card);
    lv_obj_remove_style_all(status_row);
    lv_obj_set_width(status_row, LV_PCT(100));
    lv_obj_set_height(status_row, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(status_row, false);
    lv_obj_set_flex_flow(status_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(status_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(status_row, 10, LV_PART_MAIN);

    s_status = ui_label(status_row, "", 20, theme->muted);
    lv_obj_t *spacer = lv_obj_create(status_row);
    lv_obj_remove_style_all(spacer);
    lv_obj_set_size(spacer, 1, 1);
    lv_obj_set_flex_grow(spacer, 1);
    s_toggle = ui_button(status_row, "", 240, 48, UI_BUTTON_PRIMARY, toggle_clicked, NULL);

    lv_obj_t *url_caption = ui_label_i18n(card, STR_SHARE_URL, 14, theme->muted);
    lv_obj_set_width(url_caption, LV_PCT(100));
    lv_label_set_long_mode(url_caption, LV_LABEL_LONG_WRAP);

    s_url = ui_label(card, "", 28, theme->muted);
    lv_obj_set_width(s_url, LV_PCT(100));
    lv_label_set_long_mode(s_url, LV_LABEL_LONG_WRAP);

    s_credentials = lv_obj_create(card);
    lv_obj_remove_style_all(s_credentials);
    lv_obj_set_width(s_credentials, LV_PCT(100));
    lv_obj_set_height(s_credentials, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(s_credentials, false);
    lv_obj_set_flex_flow(s_credentials, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_credentials, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_credentials, 14, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_credentials, lv_color_hex(theme->panel_alt), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_credentials, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_credentials, lv_color_hex(theme->border), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_credentials, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(s_credentials, 10, LV_PART_MAIN);

    ui_label_i18n(s_credentials, STR_SHARE_SIGN_IN, 16, theme->muted);
    s_username = ui_label(s_credentials, "", 20, theme->text);
    s_password = ui_label(s_credentials, "", 28, theme->accent);
    ui_label_i18n(s_credentials, STR_SHARE_PASSWORD_RANDOM, 14, theme->muted);

    s_error = ui_label_i18n(card, STR_SHARE_FAILED, 14, theme->danger);
    lv_obj_set_hidden(s_error, true);

    lv_obj_t *note = ui_label_i18n(card, STR_SHARE_NOTE, 16, theme->muted);
    lv_obj_set_width(note, LV_PCT(100));
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);

    update_view();
    return root;
}
