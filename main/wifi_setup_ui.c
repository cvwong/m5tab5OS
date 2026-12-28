#include "wifi_setup_ui.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app_shell.h"
#include "esp_err.h"
#include "esp_log.h"
#include "lvgl.h"
#include "theme.h"
#include "ui_kit.h"
#include "ui_prompt.h"
#include "wifi_manager.h"

static const char *TAG = "wifi_setup_ui";

static lv_obj_t *s_overlay;
static lv_obj_t *s_status;
static lv_obj_t *s_list;
static lv_timer_t *s_timer;
static bool s_results_shown;
static bool s_show_connection_status;
static bool s_connect_error;
static bool s_waiting_for_setup_stop;
static char s_selected_ssid[33];

static void network_clicked(lv_event_t *event);

static i18n_str_t wifi_state_string(wifi_manager_state_t state)
{
    switch (state) {
    case WIFI_MGR_STATE_CONNECTED:
        return STR_WIFI_CONNECTED_MSG;
    case WIFI_MGR_STATE_CONNECTING:
        return STR_WIFI_CONNECTING;
    case WIFI_MGR_STATE_DISCONNECTED:
        return STR_WIFI_DISCONNECTED;
    case WIFI_MGR_STATE_SETUP_FAILED:
        return STR_WIFI_SETUP_FAILED;
    case WIFI_MGR_STATE_PROVISIONING:
        return STR_WIFI_PROVISIONING;
    case WIFI_MGR_STATE_UNPROVISIONED:
        return STR_WIFI_UNPROVISIONED;
    case WIFI_MGR_STATE_UNAVAILABLE:
        return STR_WIFI_UNAVAILABLE;
    case WIFI_MGR_STATE_STARTING:
    default:
        return STR_WIFI_STARTING;
    }
}

static void populate_list(void)
{
    if (s_list == NULL) {
        return;
    }

    const theme_palette_t *theme = theme_palette();
    lv_obj_clean(s_list);

    uint16_t count = wifi_manager_scan_count();
    for (uint16_t i = 0; i < count; ++i) {
        wifi_ap_record_t record;
        if (!wifi_manager_scan_get_result(i, &record)) {
            break;
        }

        lv_obj_t *row = lv_button_create(s_list);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, 52);
        lv_obj_set_style_bg_color(row, lv_color_hex(theme->panel_alt), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_hex(theme->border), LV_PART_MAIN);
        lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
        lv_obj_set_style_radius(row, 10, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(row, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_hor(row, 14, LV_PART_MAIN);
        lv_obj_set_style_pad_ver(row, 0, LV_PART_MAIN);
        lv_obj_set_style_pad_column(row, 10, LV_PART_MAIN);
        lv_obj_set_scrollable(row, false);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_add_event_cb(row, network_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *name = ui_label(row, (const char *)record.ssid, 18, theme->text);
        lv_obj_set_flex_grow(name, 1);
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);

        ui_label_i18n(row, record.authmode == WIFI_AUTH_OPEN ? STR_WIFI_OPEN : STR_WIFI_SECURED,
                      14, theme->muted);
    }
}

static bool password_save_cb(const char *text, void *user_data)
{
    (void)user_data;
    esp_err_t err = wifi_manager_connect(s_selected_ssid, text);
    if (err != ESP_OK) {
        s_connect_error = true;
        ESP_LOGW(TAG, "Could not start connection: %s", esp_err_to_name(err));
        return false;
    }
    s_connect_error = false;
    s_show_connection_status = true;
    return true;
}

static void network_clicked(lv_event_t *event)
{
    uint16_t index = (uint16_t)(uintptr_t)lv_event_get_user_data(event);
    wifi_ap_record_t record;
    if (!wifi_manager_scan_get_result(index, &record)) {
        return;
    }

    snprintf(s_selected_ssid, sizeof(s_selected_ssid), "%s", (const char *)record.ssid);
    ESP_LOGI(TAG, "Selected SSID %s", s_selected_ssid);
    s_connect_error = false;

    if (record.authmode == WIFI_AUTH_OPEN) {
        esp_err_t err = wifi_manager_connect(s_selected_ssid, "");
        if (err != ESP_OK) {
            s_connect_error = true;
            ESP_LOGW(TAG, "Could not start connection: %s", esp_err_to_name(err));
        } else {
            s_show_connection_status = true;
        }
        return;
    }

    ui_prompt_open_password(STR_WIFI_PASSWORD, "", password_save_cb, NULL);
}

static void close_clicked(lv_event_t *event)
{
    (void)event;
    wifi_setup_ui_close();
}

static void request_scan(void)
{
    wifi_manager_status_t wifi;
    wifi_manager_get_status(&wifi);
    if (wifi.state == WIFI_MGR_STATE_PROVISIONING) {
        esp_err_t err = wifi_manager_stop_setup();
        if (err == ESP_OK) {
            s_waiting_for_setup_stop = true;
            if (s_status != NULL) {
                ui_label_set_i18n(s_status, STR_WIFI_STOPPING_SETUP);
            }
            ESP_LOGI(TAG, "Stopping phone setup before scanning");
            return;
        }
        ESP_LOGW(TAG, "Could not stop phone setup: %s", esp_err_to_name(err));
        if (err != ESP_ERR_INVALID_STATE) {
            return;
        }
    }

    s_waiting_for_setup_stop = false;
    esp_err_t err = wifi_manager_scan_start();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "Could not start scan: %s", esp_err_to_name(err));
    }
}

static void scan_clicked(lv_event_t *event)
{
    (void)event;
    s_results_shown = false;
    s_show_connection_status = false;
    s_connect_error = false;
    if (s_list != NULL) {
        lv_obj_clean(s_list);
    }
    if (s_status != NULL) {
        ui_label_set_i18n(s_status, STR_WIFI_SCANNING);
    }
    request_scan();
}

static void phone_clicked(lv_event_t *event)
{
    (void)event;
    wifi_setup_ui_close();
    app_shell_show_wifi_setup();
}

static void update_status(void)
{
    if (s_status == NULL) {
        return;
    }

    if (s_waiting_for_setup_stop) {
        wifi_manager_status_t wifi;
        wifi_manager_get_status(&wifi);
        if (wifi.state == WIFI_MGR_STATE_PROVISIONING) {
            ui_label_set_i18n(s_status, STR_WIFI_STOPPING_SETUP);
            return;
        }
        s_waiting_for_setup_stop = false;
        esp_err_t err = wifi_manager_scan_start();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            ESP_LOGW(TAG, "Could not start scan: %s", esp_err_to_name(err));
        }
    }

    if (s_connect_error) {
        ui_label_set_i18n(s_status, STR_WIFI_CONNECT_FAILED);
        return;
    }

    if (s_show_connection_status) {
        wifi_manager_status_t wifi;
        wifi_manager_get_status(&wifi);
        if (wifi.message[0] != '\0') {
            ui_label_set_text(s_status, wifi.message);
        } else {
            ui_label_set_i18n(s_status, wifi_state_string(wifi.state));
        }
        return;
    }

    switch (wifi_manager_scan_state()) {
    case WIFI_MANAGER_SCAN_RUNNING:
        ui_label_set_i18n(s_status, STR_WIFI_SCANNING);
        break;
    case WIFI_MANAGER_SCAN_DONE:
        if (!s_results_shown) {
            populate_list();
            s_results_shown = true;
        }
        ui_label_set_i18n(s_status, wifi_manager_scan_count() == 0
                                         ? STR_WIFI_NO_NETWORKS
                                         : STR_WIFI_SELECT_NETWORK);
        break;
    default:
        ui_label_set_i18n(s_status, STR_WIFI_SCAN_FAILED);
        break;
    }
}

static void tick_cb(lv_timer_t *timer)
{
    (void)timer;
    update_status();
}

void wifi_setup_ui_open(void)
{
    ESP_LOGI(TAG, "Opening on-device Wi-Fi networks screen");
    if (s_overlay != NULL) {
        wifi_setup_ui_close();
    }

    s_results_shown = false;
    s_show_connection_status = false;
    s_connect_error = false;
    s_waiting_for_setup_stop = false;
    s_selected_ssid[0] = '\0';

    const theme_palette_t *theme = theme_palette();
    s_overlay = ui_overlay_create(lv_layer_top());
    lv_obj_t *panel = ui_modal_panel(s_overlay, 900, 600);

    lv_obj_t *title = ui_label_i18n(panel, STR_WIFI_NETWORKS, 28, theme->text);
    lv_obj_set_pos(title, 30, 20);

    s_status = ui_label(panel, "", 16, theme->muted);
    lv_obj_set_pos(s_status, 30, 64);
    lv_obj_set_width(s_status, 840);
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_DOT);

    s_list = lv_obj_create(panel);
    lv_obj_set_pos(s_list, 30, 100);
    lv_obj_set_size(s_list, 840, 360);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_list, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_list, 6, LV_PART_MAIN);
    lv_obj_set_scrollable(s_list, true);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);

    lv_obj_t *rescan = ui_button_i18n(panel, STR_WIFI_RESCAN, 200, 56, UI_BUTTON_PRIMARY,
                                      scan_clicked, NULL);
    lv_obj_set_pos(rescan, 30, 520);
    lv_obj_t *phone = ui_button_i18n(panel, STR_WIFI_PHONE_SETUP, 200, 56,
                                     UI_BUTTON_SECONDARY, phone_clicked, NULL);
    lv_obj_set_pos(phone, 250, 520);
    lv_obj_t *close = ui_button_i18n(panel, STR_CLOSE, 160, 56, UI_BUTTON_SECONDARY,
                                     close_clicked, NULL);
    lv_obj_set_pos(close, 690, 520);

    s_timer = lv_timer_create(tick_cb, 200, NULL);
    request_scan();
    update_status();
}

void wifi_setup_ui_close(void)
{
    if (s_timer != NULL) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    if (s_overlay != NULL) {
        lv_obj_delete(s_overlay);
        s_overlay = NULL;
    }
    s_status = NULL;
    s_list = NULL;
    s_results_shown = false;
    s_show_connection_status = false;
    s_connect_error = false;
    s_waiting_for_setup_stop = false;
    s_selected_ssid[0] = '\0';
}

bool wifi_setup_ui_is_open(void)
{
    return s_overlay != NULL;
}
