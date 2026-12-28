#include "app_settings_ui.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_registry.h"
#include "app_settings.h"
#include "app_shell.h"
#include "bsp/esp-bsp.h"
#include "esp_app_desc.h"
#include "ota_manager.h"
#include "storage.h"
#include "theme.h"
#include "ui_kit.h"
#include "wifi_manager.h"

static lv_obj_t *s_wifi_status;
static lv_obj_t *s_wifi_ssid;
static lv_obj_t *s_wifi_ip;
static lv_obj_t *s_wifi_button;

static lv_obj_t *s_brightness_slider;
static lv_obj_t *s_brightness_value;

static lv_obj_t *s_ota_status;
static lv_obj_t *s_ota_progress;
static lv_obj_t *s_ota_button;

static lv_obj_t *s_storage_sd;
static lv_obj_t *s_storage_usb;

static uint32_t s_shortcut_mask;
static int s_last_wifi_state = -1;
static int s_last_ota_state = -1;
static int s_last_ota_progress = -1;

static lv_obj_t *make_row(lv_obj_t *parent)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(row, false);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 10, LV_PART_MAIN);
    return row;
}

static lv_obj_t *make_spacer(lv_obj_t *parent)
{
    lv_obj_t *spacer = lv_obj_create(parent);
    lv_obj_remove_style_all(spacer);
    lv_obj_set_size(spacer, 1, 1);
    lv_obj_set_flex_grow(spacer, 1);
    return spacer;
}

static lv_obj_t *make_card(lv_obj_t *parent)
{
    lv_obj_t *card = ui_card(parent);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 10, LV_PART_MAIN);
    return card;
}

static lv_obj_t *make_switch(lv_obj_t *parent, bool checked, lv_event_cb_t callback,
                             void *user_data)
{
    lv_obj_t *sw = lv_switch_create(parent);
    ui_style_switch(sw);
    lv_obj_set_size(sw, 58, 30);
    if (checked) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    if (callback != NULL) {
        lv_obj_add_event_cb(sw, callback, LV_EVENT_VALUE_CHANGED, user_data);
    }
    return sw;
}

static uint32_t wifi_color(wifi_manager_state_t state)
{
    const theme_palette_t *theme = theme_palette();
    switch (state) {
    case WIFI_MGR_STATE_CONNECTED:
        return theme->success;
    case WIFI_MGR_STATE_PROVISIONING:
    case WIFI_MGR_STATE_CONNECTING:
    case WIFI_MGR_STATE_DISCONNECTED:
        return theme->warning;
    case WIFI_MGR_STATE_SETUP_FAILED:
    case WIFI_MGR_STATE_UNAVAILABLE:
        return theme->danger;
    default:
        return theme->muted;
    }
}

static const char *wifi_status_text(wifi_manager_state_t state)
{
    switch (state) {
    case WIFI_MGR_STATE_STARTING:
        return i18n(STR_WIFI_STARTING);
    case WIFI_MGR_STATE_UNPROVISIONED:
        return i18n(STR_WIFI_UNPROVISIONED);
    case WIFI_MGR_STATE_PROVISIONING:
        return i18n(STR_WIFI_PROVISIONING);
    case WIFI_MGR_STATE_CONNECTING:
        return i18n(STR_WIFI_CONNECTING);
    case WIFI_MGR_STATE_CONNECTED:
        return i18n(STR_WIFI_CONNECTED);
    case WIFI_MGR_STATE_DISCONNECTED:
        return i18n(STR_WIFI_DISCONNECTED);
    case WIFI_MGR_STATE_SETUP_FAILED:
        return i18n(STR_WIFI_SETUP_FAILED);
    case WIFI_MGR_STATE_UNAVAILABLE:
    default:
        return i18n(STR_WIFI_UNAVAILABLE);
    }
}

static const char *wifi_button_text(wifi_manager_state_t state)
{
    switch (state) {
    case WIFI_MGR_STATE_STARTING:
        return i18n(STR_WIFI_STARTING_BUTTON);
    case WIFI_MGR_STATE_UNAVAILABLE:
        return i18n(STR_WIFI_UNAVAILABLE_BUTTON);
    case WIFI_MGR_STATE_PROVISIONING:
        return i18n(STR_SHOW_SETUP);
    case WIFI_MGR_STATE_SETUP_FAILED:
        return i18n(STR_TRY_AGAIN);
    case WIFI_MGR_STATE_CONNECTED:
        return i18n(STR_WIFI_PHONE_SETUP);
    default:
        return i18n(STR_WIFI_PHONE_SETUP);
    }
}

static bool wifi_button_enabled(wifi_manager_state_t state)
{
    return state != WIFI_MGR_STATE_STARTING && state != WIFI_MGR_STATE_UNAVAILABLE;
}

static void update_wifi_section(void)
{
    wifi_manager_status_t status;
    wifi_manager_get_status(&status);

    if (s_last_wifi_state != (int)status.state) {
        s_last_wifi_state = (int)status.state;
        ui_label_set_text(s_wifi_status, wifi_status_text(status.state));
        lv_obj_set_style_text_color(s_wifi_status,
                                    lv_color_hex(wifi_color(status.state)), LV_PART_MAIN);
        ui_button_set_text(s_wifi_button, wifi_button_text(status.state));
        ui_button_set_enabled(s_wifi_button, wifi_button_enabled(status.state));
    }

    ui_label_set_text(s_wifi_ssid, status.ssid[0] ? status.ssid : i18n(STR_NOT_CONNECTED));
    ui_label_set_text(s_wifi_ip, status.ip[0] ? status.ip : "-");
}

static void wifi_button_clicked(lv_event_t *event)
{
    (void)event;
    app_shell_show_wifi_setup();
}

static void wifi_scan_clicked(lv_event_t *event)
{
    (void)event;
    app_shell_show_wifi_networks();
}

static void create_network_card(lv_obj_t *root)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *card = make_card(root);
    ui_label_i18n(card, STR_SETTINGS_NETWORK, 20, theme->text);

    lv_obj_t *row = make_row(card);
    s_wifi_status = ui_label(row, "", 20, theme->text);
    make_spacer(row);
    lv_obj_t *scan_button = ui_button_i18n(row, STR_WIFI_NETWORKS, 210, 44,
                                           UI_BUTTON_PRIMARY, wifi_scan_clicked, NULL);
    (void)scan_button;
    s_wifi_button = ui_button(row, "", 210, 44, UI_BUTTON_SECONDARY, wifi_button_clicked, NULL);

    lv_obj_t *network_row = make_row(card);
    lv_obj_t *network_caption = ui_label_i18n(network_row, STR_NETWORK, 16, theme->muted);
    lv_obj_set_width(network_caption, 140);
    s_wifi_ssid = ui_label(network_row, "-", 16, theme->text);
    lv_obj_set_width(s_wifi_ssid, 520);
    lv_label_set_long_mode(s_wifi_ssid, LV_LABEL_LONG_DOT);

    lv_obj_t *ip_row = make_row(card);
    lv_obj_t *ip_caption = ui_label_i18n(ip_row, STR_IP_ADDRESS, 16, theme->muted);
    lv_obj_set_width(ip_caption, 140);
    s_wifi_ip = ui_label(ip_row, "-", 16, theme->text);
}

static void brightness_changed(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    int value = (int)lv_slider_get_value(s_brightness_slider);
    if (code == LV_EVENT_VALUE_CHANGED) {
        char text[8];
        snprintf(text, sizeof(text), "%d%%", value);
        ui_label_set_text(s_brightness_value, text);
        bsp_display_brightness_set(value);
    } else if (code == LV_EVENT_RELEASED) {
        app_settings_set_brightness((uint8_t)value);
    }
}

static void theme_mode_clicked(lv_event_t *event)
{
    theme_mode_t mode = (theme_mode_t)(intptr_t)lv_event_get_user_data(event);
    if (mode != theme_mode()) {
        theme_set_mode(mode);
        app_shell_rebuild();
    }
}

static void accent_clicked(lv_event_t *event)
{
    theme_accent_t accent = (theme_accent_t)(intptr_t)lv_event_get_user_data(event);
    if (accent != theme_accent()) {
        theme_set_accent(accent);
        app_shell_rebuild();
    }
}

static void language_clicked(lv_event_t *event)
{
    ui_language_t language = (ui_language_t)(intptr_t)lv_event_get_user_data(event);
    if (language != i18n_language()) {
        i18n_set_language(language);
        app_shell_rebuild();
    }
}

static void create_display_card(lv_obj_t *root)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *card = make_card(root);
    ui_label_i18n(card, STR_SETTINGS_DISPLAY, 20, theme->text);

    lv_obj_t *theme_row = make_row(card);
    lv_obj_t *theme_caption = ui_label_i18n(theme_row, STR_THEME, 16, theme->muted);
    lv_obj_set_width(theme_caption, 220);
    make_spacer(theme_row);
    ui_button_i18n(theme_row, STR_THEME_DARK, 118, 44,
                   theme_mode() == THEME_MODE_DARK ? UI_BUTTON_PRIMARY : UI_BUTTON_SECONDARY,
                   theme_mode_clicked, (void *)(intptr_t)THEME_MODE_DARK);
    ui_button_i18n(theme_row, STR_THEME_LIGHT, 118, 44,
                   theme_mode() == THEME_MODE_LIGHT ? UI_BUTTON_PRIMARY : UI_BUTTON_SECONDARY,
                   theme_mode_clicked, (void *)(intptr_t)THEME_MODE_LIGHT);

    lv_obj_t *accent_row = make_row(card);
    lv_obj_t *accent_caption = ui_label_i18n(accent_row, STR_ACCENT, 16, theme->muted);
    lv_obj_set_width(accent_caption, 220);
    make_spacer(accent_row);
    static const i18n_str_t color_names[THEME_ACCENT_COUNT] = {
        STR_COLOR_BLUE, STR_COLOR_GREEN, STR_COLOR_PURPLE, STR_COLOR_ORANGE,
    };
    for (int i = 0; i < THEME_ACCENT_COUNT; ++i) {
        lv_obj_t *button = lv_button_create(accent_row);
        lv_obj_set_size(button, 112, 44);
        lv_obj_set_style_bg_color(button, lv_color_hex(theme_accent_color((theme_accent_t)i)),
                                  LV_PART_MAIN);
        lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_color(button, lv_color_hex(theme->text), LV_PART_MAIN);
        lv_obj_set_style_border_width(button, (int)i == (int)theme_accent() ? 3 : 0,
                                      LV_PART_MAIN);
        lv_obj_set_style_shadow_width(button, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(button, 22, LV_PART_MAIN);
        lv_obj_set_style_pad_all(button, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(button, accent_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *label = ui_label_i18n(button, color_names[i], 14, theme->on_accent);
        lv_obj_center(label);
    }

    lv_obj_t *brightness_row = make_row(card);
    lv_obj_t *brightness_caption = ui_label_i18n(brightness_row, STR_BRIGHTNESS, 16,
                                                 theme->muted);
    lv_obj_set_width(brightness_caption, 220);
    s_brightness_slider = lv_slider_create(brightness_row);
    ui_style_slider(s_brightness_slider);
    lv_obj_set_size(s_brightness_slider, 340, 16);
    lv_slider_set_range(s_brightness_slider, 5, 100);
    uint8_t brightness = app_settings_get_brightness(70);
    lv_slider_set_value(s_brightness_slider, brightness, LV_ANIM_OFF);
    lv_obj_add_event_cb(s_brightness_slider, brightness_changed, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_brightness_slider, brightness_changed, LV_EVENT_RELEASED, NULL);
    s_brightness_value = ui_label(brightness_row, "", 28, theme->text);
    lv_obj_set_style_text_font(s_brightness_value, ui_display_font(28), LV_PART_MAIN);
    char brightness_text[8];
    snprintf(brightness_text, sizeof(brightness_text), "%u%%", brightness);
    ui_label_set_text(s_brightness_value, brightness_text);
}

static void create_language_card(lv_obj_t *root)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *card = make_card(root);
    ui_label_i18n(card, STR_SETTINGS_LANGUAGE, 20, theme->text);

    lv_obj_t *row = make_row(card);
    lv_obj_t *caption = ui_label_i18n(row, STR_LANGUAGE, 16, theme->muted);
    lv_obj_set_width(caption, 220);
    make_spacer(row);
    lv_obj_t *english = ui_button(row, "English", 140, 44,
                                  i18n_language() == UI_LANG_EN ? UI_BUTTON_PRIMARY
                                                               : UI_BUTTON_SECONDARY,
                                  language_clicked, (void *)(intptr_t)UI_LANG_EN);
    (void)english;
    lv_obj_t *chinese = ui_button(row, "简体中文", 140, 44,
                                  i18n_language() == UI_LANG_ZH ? UI_BUTTON_PRIMARY
                                                               : UI_BUTTON_SECONDARY,
                                  language_clicked, (void *)(intptr_t)UI_LANG_ZH);
    lv_obj_set_style_text_font(ui_button_label(chinese), &lv_font_source_han_sans_sc_16_cjk,
                               LV_PART_MAIN);
}

static void sidebar_visible_changed(lv_event_t *event)
{
    lv_obj_t *sw = (lv_obj_t *)lv_event_get_target(event);
    app_shell_set_sidebar_visible(lv_obj_has_state(sw, LV_STATE_CHECKED));
}

static void shortcut_changed(lv_event_t *event)
{
    intptr_t index = (intptr_t)lv_event_get_user_data(event);
    lv_obj_t *sw = (lv_obj_t *)lv_event_get_target(event);
    uint32_t bit = 1u << index;
    if (lv_obj_has_state(sw, LV_STATE_CHECKED)) {
        s_shortcut_mask |= bit;
    } else {
        s_shortcut_mask &= ~bit;
    }
}

static void save_shortcuts_clicked(lv_event_t *event)
{
    (void)event;
    app_settings_set_u32(APP_SETTING_SHORTCUTS, s_shortcut_mask);
    app_shell_rebuild();
}

static void create_sidebar_card(lv_obj_t *root)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *card = make_card(root);
    ui_label_i18n(card, STR_SETTINGS_SIDEBAR, 20, theme->text);

    lv_obj_t *show_row = make_row(card);
    ui_label_i18n(show_row, STR_SHOW_SIDEBAR, 16, theme->text);
    make_spacer(show_row);
    make_switch(show_row, app_shell_sidebar_visible(), sidebar_visible_changed, NULL);

    lv_obj_t *hint = ui_label_i18n(card, STR_SHORTCUTS_HINT, 14, theme->muted);
    lv_obj_set_width(hint, LV_PCT(100));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);

    if (!app_settings_get_u32(APP_SETTING_SHORTCUTS, &s_shortcut_mask)) {
        s_shortcut_mask = app_registry_default_shortcuts();
    }

    size_t count = 0;
    const app_descriptor_t *apps = app_registry_all(&count);
    for (size_t i = 0; i < count && i < 32; ++i) {
        if (strcmp(apps[i].id, APP_ID_HOME) == 0) {
            continue;
        }
        lv_obj_t *row = make_row(card);
        ui_label_i18n(row, apps[i].title, 16, theme->text);
        make_spacer(row);
        make_switch(row, (s_shortcut_mask & (1u << i)) != 0, shortcut_changed,
                    (void *)(intptr_t)i);
    }

    lv_obj_t *save_row = make_row(card);
    make_spacer(save_row);
    ui_button_i18n(save_row, STR_SAVE_SHORTCUTS, 210, 44, UI_BUTTON_PRIMARY,
                   save_shortcuts_clicked, NULL);
}

static void ota_button_clicked(lv_event_t *event)
{
    (void)event;
    ota_manager_start();
}

static void update_ota_section(void)
{
    ota_manager_status_t status;
    ota_manager_get_status(&status);
    const theme_palette_t *theme = theme_palette();

    if (s_last_ota_state != (int)status.state) {
        s_last_ota_state = (int)status.state;
        bool running = status.state == OTA_MANAGER_STATE_RUNNING ||
                       status.state == OTA_MANAGER_STATE_SUCCESS;
        lv_obj_set_hidden(s_ota_progress, !running);
        bool enabled = ota_manager_url_configured() &&
                       (status.state == OTA_MANAGER_STATE_IDLE ||
                        status.state == OTA_MANAGER_STATE_FAILED);
        ui_button_set_enabled(s_ota_button, enabled);
        lv_obj_set_style_text_color(s_ota_status,
                                    lv_color_hex(status.state == OTA_MANAGER_STATE_FAILED
                                                     ? theme->danger
                                                     : theme->muted),
                                    LV_PART_MAIN);
    }

    if (status.state == OTA_MANAGER_STATE_RUNNING) {
        if (status.progress != s_last_ota_progress) {
            lv_bar_set_value(s_ota_progress, status.progress, LV_ANIM_OFF);
            s_last_ota_progress = status.progress;
        }
    } else if (status.state == OTA_MANAGER_STATE_SUCCESS) {
        if (s_last_ota_progress != 100) {
            lv_bar_set_value(s_ota_progress, 100, LV_ANIM_OFF);
            s_last_ota_progress = 100;
        }
    }
    ui_label_set_text(s_ota_status, status.message);
}

static void create_firmware_card(lv_obj_t *root)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *card = make_card(root);
    ui_label_i18n(card, STR_SETTINGS_FIRMWARE, 20, theme->text);

    char version_text[48];
    snprintf(version_text, sizeof(version_text), "%s v%s", i18n(STR_VERSION),
             esp_app_get_description()->version);
    ui_label(card, version_text, 16, theme->text);

    ui_label_i18n(card, ota_manager_url_configured() ? STR_OTA_CONFIGURED
                                                     : STR_OTA_NOT_CONFIGURED,
                  14, theme->muted);

    s_ota_status = ui_label(card, "", 16, theme->muted);
    lv_obj_set_width(s_ota_status, LV_PCT(100));
    lv_label_set_long_mode(s_ota_status, LV_LABEL_LONG_WRAP);

    s_ota_progress = lv_bar_create(card);
    lv_obj_set_size(s_ota_progress, LV_PCT(100), 12);
    lv_bar_set_range(s_ota_progress, 0, 100);
    lv_bar_set_value(s_ota_progress, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_ota_progress, lv_color_hex(theme->panel_alt), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_ota_progress, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_ota_progress, lv_color_hex(theme->accent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_ota_progress, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_hidden(s_ota_progress, true);

    lv_obj_t *row = make_row(card);
    make_spacer(row);
    s_ota_button = ui_button_i18n(row, STR_CHECK_UPDATES, 230, 44, UI_BUTTON_PRIMARY,
                                  ota_button_clicked, NULL);
    ui_button_set_enabled(s_ota_button, false);
}

static void update_storage_section(void)
{
    const theme_palette_t *theme = theme_palette();
    bool sd = storage_sd_mounted();
    bool usb = storage_usb_mounted();
    if (s_storage_sd != NULL) {
        ui_label_set_i18n(s_storage_sd, sd ? STR_MOUNTED : STR_NOT_MOUNTED);
        lv_obj_set_style_text_color(s_storage_sd,
                                    lv_color_hex(sd ? theme->success : theme->muted),
                                    LV_PART_MAIN);
    }
    if (s_storage_usb != NULL) {
        ui_label_set_i18n(s_storage_usb, usb ? STR_MOUNTED : STR_NOT_MOUNTED);
        lv_obj_set_style_text_color(s_storage_usb,
                                    lv_color_hex(usb ? theme->success : theme->muted),
                                    LV_PART_MAIN);
    }
}

static void create_about_card(lv_obj_t *root)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *card = make_card(root);
    ui_label_i18n(card, STR_SETTINGS_ABOUT, 20, theme->text);
    ui_label(card, "M5Tab5 OS", 20, theme->accent);
    ui_label_i18n(card, STR_ABOUT_TEXT, 16, theme->muted);

    lv_obj_t *storage_title = ui_label_i18n(card, STR_STORAGE, 16, theme->text);
    lv_obj_set_style_margin_top(storage_title, 8, LV_PART_MAIN);

    lv_obj_t *sd_row = make_row(card);
    ui_label_i18n(sd_row, STR_SD_CARD, 16, theme->muted);
    make_spacer(sd_row);
    s_storage_sd = ui_label_i18n(sd_row, STR_NOT_MOUNTED, 16, theme->muted);

    lv_obj_t *usb_row = make_row(card);
    ui_label_i18n(usb_row, STR_USB_DRIVE, 16, theme->muted);
    make_spacer(usb_row);
    s_storage_usb = ui_label_i18n(usb_row, STR_NOT_MOUNTED, 16, theme->muted);
}

void app_settings_ui_tick(void)
{
    if (s_wifi_status == NULL) {
        return;
    }
    update_wifi_section();
    update_ota_section();
    update_storage_section();
}

lv_obj_t *app_settings_ui_create(lv_obj_t *parent)
{
    s_wifi_status = NULL;
    s_ota_status = NULL;
    s_storage_sd = NULL;
    s_storage_usb = NULL;
    s_last_wifi_state = -1;
    s_last_ota_state = -1;
    s_last_ota_progress = -1;

    lv_obj_t *root = lv_obj_create(parent);
    ui_apply_screen(root);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_scrollable(root, true);
    lv_obj_set_scroll_dir(root, LV_DIR_VER);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 22, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 14, LV_PART_MAIN);

    create_network_card(root);
    create_display_card(root);
    create_language_card(root);
    create_sidebar_card(root);
    create_firmware_card(root);
    create_about_card(root);

    update_wifi_section();
    update_ota_section();
    update_storage_section();
    return root;
}
