#include "app_shell.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "alarm_service.h"
#include "app_registry.h"
#include "app_settings.h"
#include "esp_log.h"
#include "esp_system.h"
#include "i18n.h"
#include "keyboard_service.h"
#include "power_service.h"
#include "share_service.h"
#include "storage.h"
#include "theme.h"
#include "time_service.h"
#include "ui_kit.h"
#include "ui_prompt.h"
#include "wifi_manager.h"
#include "wifi_setup_ui.h"

#define TOP_BAR_HEIGHT 64
#define SIDEBAR_WIDTH 80
#define MAX_SHORTCUTS 32

static const char *TAG = "app_shell";

static lv_obj_t *s_screen;
static lv_obj_t *s_top_bar;
static lv_obj_t *s_sidebar;
static lv_obj_t *s_content;
static lv_obj_t *s_title;
static lv_obj_t *s_clock;
static lv_obj_t *s_sd_icon;
static lv_obj_t *s_usb_icon;
static lv_obj_t *s_wifi_icon;
static lv_obj_t *s_keyboard_icon;
static lv_obj_t *s_battery_icon;
static lv_obj_t *s_battery_label;

static lv_obj_t *s_upload_toast;
static lv_obj_t *s_upload_toast_label;
static bool s_upload_toast_visible;
static uint32_t s_upload_toast_hide_at;

static lv_obj_t *s_wifi_overlay;
static lv_obj_t *s_wifi_ssid;
static lv_obj_t *s_wifi_pop;
static lv_obj_t *s_wifi_message;

static lv_obj_t *s_shortcut_buttons[MAX_SHORTCUTS];
static const app_descriptor_t *s_shortcut_apps[MAX_SHORTCUTS];
static size_t s_shortcut_count;

static const app_descriptor_t *s_current;
static char s_current_id[24];
static char s_launch_arg[256];
static char s_pending_id[24];
static char s_pending_arg[256];
static bool s_pending_open;

static int s_width;
static int s_height;
static bool s_sidebar_visible;
static bool s_wifi_modal_visible;
static wifi_manager_state_t s_last_wifi_state = WIFI_MGR_STATE_STARTING;
static bool s_rebuild_pending;
static bool s_initialized;
static lv_timer_t *s_tick_timer;

static void shell_activate(const app_descriptor_t *app, const char *arg);
static void shell_build_chrome(void);
static void shell_tick_cb(lv_timer_t *timer);
static void show_wifi_modal(const wifi_manager_status_t *status);
static void hide_wifi_modal(void);

static uint32_t wifi_state_color(wifi_manager_state_t state)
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
    case WIFI_MGR_STATE_STARTING:
    case WIFI_MGR_STATE_UNPROVISIONED:
    default:
        return theme->muted;
    }
}

static void update_sidebar_selection(void)
{
    const theme_palette_t *theme = theme_palette();
    for (size_t i = 0; i < s_shortcut_count; ++i) {
        lv_obj_t *button = s_shortcut_buttons[i];
        if (button == NULL) {
            continue;
        }
        bool active = s_current != NULL && s_current == s_shortcut_apps[i];
        lv_obj_set_style_bg_color(button, lv_color_hex(active ? theme->accent : theme->sidebar),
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

static void layout_content(void)
{
    if (s_sidebar == NULL || s_content == NULL) {
        return;
    }
    lv_obj_set_hidden(s_sidebar, !s_sidebar_visible);
    lv_obj_set_pos(s_content, s_sidebar_visible ? SIDEBAR_WIDTH : 0, TOP_BAR_HEIGHT);
    lv_obj_set_size(s_content, s_width - (s_sidebar_visible ? SIDEBAR_WIDTH : 0),
                    s_height - TOP_BAR_HEIGHT);
}

static void sidebar_button_clicked(lv_event_t *event)
{
    const app_descriptor_t *app = (const app_descriptor_t *)lv_event_get_user_data(event);
    if (app != NULL) {
        app_shell_open(app->id);
    }
}

static void sidebar_toggle_clicked(lv_event_t *event)
{
    (void)event;
    app_shell_set_sidebar_visible(!s_sidebar_visible);
}

static void home_clicked(lv_event_t *event)
{
    (void)event;
    app_shell_home();
}

static void set_button_symbol_size(lv_obj_t *button, int size)
{
    lv_obj_t *label = ui_button_label(button);
    if (label != NULL) {
        lv_obj_set_style_text_font(label, ui_symbol_font(size), LV_PART_MAIN);
    }
}

static void create_sidebar_shortcuts(void)
{
    s_shortcut_count = 0;
    memset(s_shortcut_buttons, 0, sizeof(s_shortcut_buttons));
    memset(s_shortcut_apps, 0, sizeof(s_shortcut_apps));

    size_t count = 0;
    const app_descriptor_t *apps = app_registry_all(&count);
    uint32_t mask;
    if (!app_settings_get_u32(APP_SETTING_SHORTCUTS, &mask)) {
        mask = app_registry_default_shortcuts();
    }

    for (size_t i = 0; i < count && s_shortcut_count < MAX_SHORTCUTS; ++i) {
        if (i >= 32 || (mask & (1u << i)) == 0) {
            continue;
        }
        const app_descriptor_t *app = &apps[i];
        lv_obj_t *button = ui_button_icon(s_sidebar, app->icon, 60, 60, UI_BUTTON_GHOST,
                                          sidebar_button_clicked, (void *)app);
        set_button_symbol_size(button, 32);
        s_shortcut_buttons[s_shortcut_count] = button;
        s_shortcut_apps[s_shortcut_count] = app;
        s_shortcut_count++;
    }
    update_sidebar_selection();
}

static void create_top_bar(void)
{
    const theme_palette_t *theme = theme_palette();
    s_top_bar = lv_obj_create(s_screen);
    lv_obj_remove_style_all(s_top_bar);
    lv_obj_set_pos(s_top_bar, 0, 0);
    lv_obj_set_size(s_top_bar, s_width, TOP_BAR_HEIGHT);
    lv_obj_set_style_bg_color(s_top_bar, lv_color_hex(theme->bar), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_top_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_top_bar, lv_color_hex(theme->border), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_top_bar, 1, LV_PART_MAIN);
    lv_obj_set_style_border_side(s_top_bar, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
    lv_obj_set_scrollable(s_top_bar, false);

    lv_obj_t *home = ui_button_icon(s_top_bar, LV_SYMBOL_HOME, 52, 52, UI_BUTTON_GHOST,
                                    home_clicked, NULL);
    set_button_symbol_size(home, 28);
    lv_obj_set_pos(home, 8, 6);

    lv_obj_t *toggle = ui_button_icon(s_top_bar, LV_SYMBOL_BARS, 52, 52, UI_BUTTON_GHOST,
                                      sidebar_toggle_clicked, NULL);
    set_button_symbol_size(toggle, 28);
    lv_obj_set_pos(toggle, 64, 6);

    s_title = ui_label(s_top_bar, "", 20, theme->text);
    lv_obj_set_pos(s_title, 128, 20);
    lv_obj_set_width(s_title, s_width - 480);
    lv_label_set_long_mode(s_title, LV_LABEL_LONG_DOT);

    lv_obj_t *status = lv_obj_create(s_top_bar);
    lv_obj_remove_style_all(status);
    lv_obj_set_size(status, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_align(status, LV_ALIGN_RIGHT_MID, -12, 0);
    lv_obj_set_flex_flow(status, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(status, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(status, 12, LV_PART_MAIN);

    s_keyboard_icon = ui_icon(status, LV_SYMBOL_KEYBOARD, 28, theme->muted);
    lv_obj_set_hidden(s_keyboard_icon, true);
    s_sd_icon = ui_icon(status, LV_SYMBOL_SD_CARD, 28, theme->muted);
    s_usb_icon = ui_icon(status, LV_SYMBOL_USB, 28, theme->muted);
    s_wifi_icon = ui_icon(status, LV_SYMBOL_WIFI, 28, theme->muted);
    s_battery_icon = ui_icon(status, LV_SYMBOL_BATTERY_EMPTY, 28, theme->muted);
    s_battery_label = ui_label(status, "", 20, theme->text);
    lv_obj_set_width(s_battery_label, 68);
    lv_obj_set_style_text_align(s_battery_label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_hidden(s_battery_icon, true);
    lv_obj_set_hidden(s_battery_label, true);
    s_clock = ui_label(status, "--:--", 20, theme->text);
    lv_obj_set_style_text_font(s_clock, ui_display_font(20), LV_PART_MAIN);
}

static void create_sidebar(void)
{
    const theme_palette_t *theme = theme_palette();
    s_sidebar = lv_obj_create(s_screen);
    lv_obj_remove_style_all(s_sidebar);
    lv_obj_set_pos(s_sidebar, 0, TOP_BAR_HEIGHT);
    lv_obj_set_size(s_sidebar, SIDEBAR_WIDTH, s_height - TOP_BAR_HEIGHT);
    lv_obj_set_style_bg_color(s_sidebar, lv_color_hex(theme->sidebar), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_sidebar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_sidebar, lv_color_hex(theme->border), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_sidebar, 1, LV_PART_MAIN);
    lv_obj_set_style_border_side(s_sidebar, LV_BORDER_SIDE_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_pad_top(s_sidebar, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(s_sidebar, 6, LV_PART_MAIN);
    lv_obj_set_scrollable(s_sidebar, true);
    lv_obj_set_flex_flow(s_sidebar, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_sidebar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_sidebar, 4, LV_PART_MAIN);
    create_sidebar_shortcuts();
}

static void create_content(void)
{
    const theme_palette_t *theme = theme_palette();
    s_content = lv_obj_create(s_screen);
    lv_obj_remove_style_all(s_content);
    lv_obj_set_style_bg_color(s_content, lv_color_hex(theme->bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_content, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_scrollable(s_content, false);
    layout_content();
}

static void modal_close_clicked(lv_event_t *event)
{
    (void)event;
    hide_wifi_modal();
}

static void modal_restart_clicked(lv_event_t *event)
{
    (void)event;
    esp_restart();
}

static void modal_networks_clicked(lv_event_t *event)
{
    (void)event;
    hide_wifi_modal();
    wifi_setup_ui_open();
}

static void create_wifi_modal(void)
{
    const theme_palette_t *theme = theme_palette();
    s_wifi_overlay = ui_overlay_create(s_screen);
    lv_obj_t *panel = ui_modal_panel(s_wifi_overlay, 840, 560);

    lv_obj_t *title = ui_label_i18n(panel, STR_WIFI_SETUP_TITLE, 32, theme->text);
    lv_obj_set_pos(title, 40, 30);

    lv_obj_t *intro = ui_label_i18n(panel, STR_WIFI_SETUP_INTRO, 16, theme->muted);
    lv_obj_set_width(intro, 760);
    lv_obj_set_pos(intro, 40, 88);
    lv_label_set_long_mode(intro, LV_LABEL_LONG_WRAP);

    lv_obj_t *network_caption = ui_label_i18n(panel, STR_SETUP_NETWORK, 14, theme->muted);
    lv_obj_set_pos(network_caption, 40, 150);
    s_wifi_ssid = ui_label(panel, "-", 28, theme->text);
    lv_obj_set_pos(s_wifi_ssid, 40, 172);

    lv_obj_t *pop_caption = ui_label_i18n(panel, STR_PROOF_OF_POSSESSION, 14, theme->muted);
    lv_obj_set_pos(pop_caption, 40, 228);
    s_wifi_pop = ui_label(panel, "-", 20, theme->text);
    lv_obj_set_pos(s_wifi_pop, 40, 250);

    lv_obj_t *instructions = ui_label_i18n(panel, STR_WIFI_SETUP_INSTRUCTIONS, 16, theme->muted);
    lv_obj_set_width(instructions, 760);
    lv_obj_set_pos(instructions, 40, 312);
    lv_label_set_long_mode(instructions, LV_LABEL_LONG_WRAP);

    s_wifi_message = ui_label(panel, "", 16, theme->danger);
    lv_obj_set_width(s_wifi_message, 760);
    lv_obj_set_pos(s_wifi_message, 40, 392);
    lv_label_set_long_mode(s_wifi_message, LV_LABEL_LONG_WRAP);
    lv_obj_set_hidden(s_wifi_message, true);

    lv_obj_t *networks = ui_button_i18n(panel, STR_WIFI_NETWORKS, 200, 56,
                                         UI_BUTTON_PRIMARY, modal_networks_clicked, NULL);
    lv_obj_set_pos(networks, 30, 476);
    lv_obj_t *close = ui_button_i18n(panel, STR_CLOSE, 160, 56, UI_BUTTON_SECONDARY,
                                     modal_close_clicked, NULL);
    lv_obj_set_pos(close, 250, 476);
    lv_obj_t *cancel = ui_button_i18n(panel, STR_CANCEL_RESTART, 240, 56,
                                      UI_BUTTON_SECONDARY, modal_restart_clicked, NULL);
    lv_obj_set_pos(cancel, 430, 476);

    lv_obj_set_hidden(s_wifi_overlay, true);
    s_wifi_modal_visible = false;
}

static void show_wifi_modal(const wifi_manager_status_t *status)
{
    if (s_wifi_overlay == NULL) {
        return;
    }
    ui_label_set_text(s_wifi_ssid, status->ap_ssid[0] ? status->ap_ssid : "-");
    ui_label_set_text(s_wifi_pop, status->pop[0] ? status->pop : "-");
    ui_label_set_text(s_wifi_message, status->setup_failed ? status->message : "");
    lv_obj_set_hidden(s_wifi_message, !status->setup_failed);
    lv_obj_set_hidden(s_wifi_overlay, false);
    lv_obj_move_foreground(s_wifi_overlay);
    s_wifi_modal_visible = true;
}

static void hide_wifi_modal(void)
{
    if (s_wifi_overlay == NULL) {
        return;
    }
    lv_obj_set_hidden(s_wifi_overlay, true);
    s_wifi_modal_visible = false;
}

static void shell_build_chrome(void)
{
    s_screen = lv_screen_active();
    ui_apply_screen(s_screen);
    lv_obj_set_scrollable(s_screen, false);

    s_width = lv_display_get_horizontal_resolution(NULL);
    s_height = lv_display_get_vertical_resolution(NULL);

    create_top_bar();
    create_sidebar();
    create_content();
    layout_content();
    create_wifi_modal();
}

static void shell_activate(const app_descriptor_t *app, const char *arg)
{
    if (app == NULL) {
        return;
    }

    ui_prompt_close();
    if (s_current != NULL && s_current != app && s_current->close != NULL) {
        s_current->close();
    }
    if (s_content != NULL) {
        lv_obj_clean(s_content);
    }

    s_current = app;
    snprintf(s_current_id, sizeof(s_current_id), "%s", app->id);
    snprintf(s_launch_arg, sizeof(s_launch_arg), "%s", arg != NULL ? arg : "");
    ui_label_set_i18n(s_title, app->title);

    lv_obj_t *root = app->create(s_content);
    if (root != NULL) {
        lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    }
    update_sidebar_selection();
}

static void shell_open_async(void *unused)
{
    (void)unused;
    if (!s_pending_open) {
        return;
    }
    s_pending_open = false;

    const app_descriptor_t *app = app_registry_find(s_pending_id);
    if (app == NULL) {
        app = app_registry_home();
    }
    shell_activate(app, s_pending_arg);
}

void app_shell_open_with_arg(const char *id, const char *arg)
{
    if (!s_initialized || id == NULL) {
        return;
    }
    snprintf(s_pending_id, sizeof(s_pending_id), "%s", id);
    snprintf(s_pending_arg, sizeof(s_pending_arg), "%s", arg != NULL ? arg : "");
    s_pending_open = true;
    if (lv_async_call(shell_open_async, NULL) != LV_RESULT_OK) {
        ESP_LOGW(TAG, "Could not queue app switch");
    }
}

void app_shell_open(const char *id)
{
    app_shell_open_with_arg(id, NULL);
}

void app_shell_home(void)
{
    app_shell_open(APP_ID_HOME);
}

void app_shell_rebuild(void)
{
    s_rebuild_pending = true;
}

static void shell_rebuild_now(void)
{
    char id[sizeof(s_current_id)];
    snprintf(id, sizeof(id), "%s", s_current_id[0] ? s_current_id : APP_ID_HOME);

    if (s_current != NULL && s_current->close != NULL) {
        s_current->close();
    }
    s_current = NULL;
    s_current_id[0] = '\0';

    lv_obj_clean(s_screen);
    s_top_bar = NULL;
    s_sidebar = NULL;
    s_content = NULL;
    s_title = NULL;
    s_clock = NULL;
    s_sd_icon = NULL;
    s_usb_icon = NULL;
    s_wifi_icon = NULL;
    s_keyboard_icon = NULL;
    s_wifi_overlay = NULL;
    s_wifi_ssid = NULL;
    s_wifi_pop = NULL;
    s_wifi_message = NULL;
    s_shortcut_count = 0;
    s_wifi_modal_visible = false;

    shell_build_chrome();
    const app_descriptor_t *app = app_registry_find(id);
    shell_activate(app != NULL ? app : app_registry_home(), NULL);
}

void app_shell_show_wifi_setup(void)
{
    wifi_manager_status_t status;
    wifi_manager_get_status(&status);
    if (status.state != WIFI_MGR_STATE_PROVISIONING) {
        if (wifi_manager_start_setup() != ESP_OK) {
            return;
        }
        wifi_manager_get_status(&status);
    }
    show_wifi_modal(&status);
}

void app_shell_show_wifi_networks(void)
{
    hide_wifi_modal();
    wifi_setup_ui_open();
}

void app_shell_set_sidebar_visible(bool visible)
{
    s_sidebar_visible = visible;
    app_settings_set_u8(APP_SETTING_SIDEBAR, visible ? 1 : 0);
    layout_content();
}

bool app_shell_sidebar_visible(void)
{
    return s_sidebar_visible;
}

const app_descriptor_t *app_shell_current(void)
{
    return s_current;
}

const char *app_shell_launch_arg(void)
{
    return s_launch_arg;
}

static void update_clock(void)
{
    time_t now = time(NULL);
    char text[8] = "--:--";
    if (now > 1700000000) {
        struct tm local;
        localtime_r(&now, &local);
        strftime(text, sizeof(text), "%H:%M", &local);
    }
    ui_label_set_text(s_clock, text);
}

static void ensure_upload_toast(void)
{
    if (s_upload_toast != NULL) {
        return;
    }
    const theme_palette_t *theme = theme_palette();
    s_upload_toast = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(s_upload_toast);
    lv_obj_set_size(s_upload_toast, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(s_upload_toast, lv_color_hex(theme->panel), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_upload_toast, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_upload_toast, lv_color_hex(theme->success), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_upload_toast, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(s_upload_toast, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(s_upload_toast, 18, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(s_upload_toast, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_column(s_upload_toast, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_upload_toast, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(s_upload_toast, false);
    lv_obj_set_clickable(s_upload_toast, false);
    lv_obj_set_flex_flow(s_upload_toast, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_upload_toast, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_align(s_upload_toast, LV_ALIGN_BOTTOM_MID, 0, -24);

    ui_icon(s_upload_toast, LV_SYMBOL_OK, 20, theme->success);
    s_upload_toast_label = ui_label(s_upload_toast, "", 18, theme->text);
    lv_label_set_long_mode(s_upload_toast_label, LV_LABEL_LONG_DOT);
    lv_obj_set_style_max_width(s_upload_toast_label, s_width > 260 ? s_width - 220 : 400,
                               LV_PART_MAIN);
    lv_obj_set_hidden(s_upload_toast, true);
    s_upload_toast_visible = false;
}

static void show_upload_toast(const char *name, uint32_t count)
{
    ensure_upload_toast();
    if (s_upload_toast == NULL || s_upload_toast_label == NULL) {
        return;
    }
    char text[192];
    if (count > 1) {
        snprintf(text, sizeof(text), "%s%s (+%u)", i18n(STR_SHARE_UPLOADED), name,
                 (unsigned)(count - 1));
    } else {
        snprintf(text, sizeof(text), "%s%s", i18n(STR_SHARE_UPLOADED), name);
    }
    ui_label_set_text(s_upload_toast_label, text);
    lv_obj_set_hidden(s_upload_toast, false);
    s_upload_toast_visible = true;
    s_upload_toast_hide_at = lv_tick_get() + 4000;
}

static void update_battery_indicator(void)
{
    if (s_battery_icon == NULL || s_battery_label == NULL) {
        return;
    }
    power_service_status_t power;
    power_service_get_status(&power);
    if (!power.available) {
        lv_obj_set_hidden(s_battery_icon, true);
        lv_obj_set_hidden(s_battery_label, true);
        return;
    }
    const theme_palette_t *theme = theme_palette();
    const char *symbol;
    uint32_t color;
    if (power.charging) {
        symbol = LV_SYMBOL_CHARGE;
        color = theme->accent;
    } else {
        if (power.percent >= 75) {
            symbol = LV_SYMBOL_BATTERY_FULL;
        } else if (power.percent >= 50) {
            symbol = LV_SYMBOL_BATTERY_3;
        } else if (power.percent >= 25) {
            symbol = LV_SYMBOL_BATTERY_2;
        } else if (power.percent >= 10) {
            symbol = LV_SYMBOL_BATTERY_1;
        } else {
            symbol = LV_SYMBOL_BATTERY_EMPTY;
        }
        if (power.percent <= 10) {
            color = theme->danger;
        } else if (power.percent <= 20) {
            color = theme->warning;
        } else {
            color = theme->success;
        }
    }
    ui_label_set_text(s_battery_icon, symbol);
    lv_obj_set_style_text_color(s_battery_icon, lv_color_hex(color), LV_PART_MAIN);
    char text[8];
    snprintf(text, sizeof(text), "%u%%", (unsigned)power.percent);
    ui_label_set_text(s_battery_label, text);
    lv_obj_set_hidden(s_battery_icon, false);
    lv_obj_set_hidden(s_battery_label, false);
}

static void shell_tick_cb(lv_timer_t *timer)
{
    (void)timer;

    wifi_manager_status_t wifi;
    wifi_manager_get_status(&wifi);

    time_service_tick();
    power_service_tick();
    update_battery_indicator();

    char upload_name[SHARE_SERVICE_UPLOAD_NAME_MAX];
    uint32_t upload_count = 0;
    if (share_service_take_upload(upload_name, sizeof(upload_name), &upload_count)) {
        show_upload_toast(upload_name, upload_count);
    }
    if (s_upload_toast_visible &&
        (int32_t)(lv_tick_get() - s_upload_toast_hide_at) >= 0) {
        s_upload_toast_visible = false;
        if (s_upload_toast != NULL) {
            lv_obj_set_hidden(s_upload_toast, true);
        }
    }

    if (s_title != NULL) {
        update_clock();
    }

    if (s_wifi_icon != NULL) {
        lv_obj_set_style_text_color(s_wifi_icon, lv_color_hex(wifi_state_color(wifi.state)),
                                    LV_PART_MAIN);
    }
    if (s_sd_icon != NULL) {
        lv_obj_set_style_text_color(
            s_sd_icon,
            lv_color_hex(storage_sd_mounted() ? theme_palette()->success : theme_palette()->muted),
            LV_PART_MAIN);
    }
    if (s_usb_icon != NULL) {
        lv_obj_set_style_text_color(
            s_usb_icon,
            lv_color_hex(storage_usb_mounted() ? theme_palette()->success
                                               : theme_palette()->muted),
            LV_PART_MAIN);
    }
    if (s_keyboard_icon != NULL) {
        bool keyboard_connected = keyboard_service_connected();
        lv_obj_set_hidden(s_keyboard_icon, !keyboard_connected);
        if (keyboard_connected) {
            lv_obj_set_style_text_color(s_keyboard_icon,
                                        lv_color_hex(theme_palette()->success),
                                        LV_PART_MAIN);
        }
    }

    if (wifi.state == WIFI_MGR_STATE_PROVISIONING) {
        if (s_last_wifi_state != WIFI_MGR_STATE_PROVISIONING && !s_wifi_modal_visible) {
            wifi_setup_ui_close();
            show_wifi_modal(&wifi);
        }
        if (s_wifi_modal_visible) {
            ui_label_set_text(s_wifi_ssid, wifi.ap_ssid[0] ? wifi.ap_ssid : "-");
            ui_label_set_text(s_wifi_pop, wifi.pop[0] ? wifi.pop : "-");
            ui_label_set_text(s_wifi_message, wifi.setup_failed ? wifi.message : "");
            lv_obj_set_hidden(s_wifi_message, !wifi.setup_failed);
        }
    } else if (s_wifi_modal_visible) {
        hide_wifi_modal();
    }
    s_last_wifi_state = wifi.state;

    alarm_service_tick();

    if (s_current != NULL && s_current->tick != NULL) {
        s_current->tick();
    }

    if (s_rebuild_pending) {
        s_rebuild_pending = false;
        shell_rebuild_now();
    }
}

void app_shell_init(void)
{
    if (s_initialized) {
        return;
    }
    s_initialized = true;
    s_sidebar_visible = app_settings_get_u8_or(APP_SETTING_SIDEBAR, 1) != 0;
    s_last_wifi_state = WIFI_MGR_STATE_STARTING;

    shell_build_chrome();
    const app_descriptor_t *home = app_registry_home();
    shell_activate(home, NULL);

    s_tick_timer = lv_timer_create(shell_tick_cb, 250, NULL);
    if (s_tick_timer == NULL) {
        ESP_LOGE(TAG, "Could not create shell timer");
    }
}
