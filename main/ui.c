#include "ui.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "app_settings.h"
#include "bsp/esp-bsp.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "lvgl.h"
#include "ota_manager.h"
#include "wifi_manager.h"

#define SCREEN_WIDTH 1280
#define SCREEN_HEIGHT 720

#define COLOR_BG 0x0b0f14
#define COLOR_TOP_BAR 0x10151c
#define COLOR_CARD 0x151b23
#define COLOR_CARD_BORDER 0x27303c
#define COLOR_PILL 0x1d2530
#define COLOR_TEXT 0xf2f5f8
#define COLOR_MUTED 0x8b97a8
#define COLOR_TEXT_DISABLED 0x657181
#define COLOR_ACCENT 0x2f8cff
#define COLOR_BUTTON_DISABLED 0x283341
#define COLOR_GREEN 0x2ecc71
#define COLOR_YELLOW 0xf5a623
#define COLOR_RED 0xff5a5f

static const char *TAG = "ui";

static lv_obj_t *s_top_wifi_dot;
static lv_obj_t *s_top_wifi_label;
static lv_obj_t *s_clock_label;
static lv_obj_t *s_date_label;

static lv_obj_t *s_wifi_card_dot;
static lv_obj_t *s_wifi_card_status;
static lv_obj_t *s_wifi_caption1;
static lv_obj_t *s_wifi_value1;
static lv_obj_t *s_wifi_caption2;
static lv_obj_t *s_wifi_value2;
static lv_obj_t *s_wifi_message;
static lv_obj_t *s_wifi_button;
static lv_obj_t *s_wifi_button_label;

static lv_obj_t *s_brightness_slider;
static lv_obj_t *s_brightness_label;

static lv_obj_t *s_ota_version_label;
static lv_obj_t *s_ota_source_label;
static lv_obj_t *s_ota_status_label;
static lv_obj_t *s_ota_progress;
static lv_obj_t *s_ota_button;
static lv_obj_t *s_ota_button_label;

static lv_obj_t *s_modal_overlay;
static lv_obj_t *s_modal_ssid;
static lv_obj_t *s_modal_pop;
static lv_obj_t *s_modal_message;

static bool s_modal_visible;
static wifi_manager_state_t s_last_wifi_state = WIFI_MGR_STATE_STARTING;
static ota_manager_state_t s_last_ota_state = OTA_MANAGER_STATE_IDLE;
static int s_last_ota_progress = -1;

static void label_set_text(lv_obj_t *label, const char *text)
{
    const char *current = lv_label_get_text(label);
    if (current == NULL || strcmp(current, text) != 0) {
        lv_label_set_text(label, text);
    }
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *text, int x, int y,
                            const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_pos(label, x, y);
    return label;
}

static lv_obj_t *make_dot(lv_obj_t *parent, int x, int y, int size, uint32_t color)
{
    lv_obj_t *dot = lv_obj_create(parent);
    lv_obj_set_scrollable(dot, false);
    lv_obj_set_pos(dot, x, y);
    lv_obj_set_size(dot, size, size);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(dot, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(dot, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(dot, 0, LV_PART_MAIN);
    return dot;
}

static lv_obj_t *make_card(lv_obj_t *parent, int x, int y, int width, int height)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_scrollable(card, false);
    lv_obj_set_pos(card, x, y);
    lv_obj_set_size(card, width, height);
    lv_obj_set_style_bg_color(card, lv_color_hex(COLOR_CARD), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(card, lv_color_hex(COLOR_CARD_BORDER), LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(card, 0, LV_PART_MAIN);
    return card;
}

static lv_obj_t *make_button(lv_obj_t *parent, const char *text, int x, int y,
                             int width, int height, lv_event_cb_t callback,
                             lv_obj_t **label_out)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_scrollable(button, false);
    lv_obj_set_pos(button, x, y);
    lv_obj_set_size(button, width, height);
    lv_obj_set_style_bg_color(button, lv_color_hex(COLOR_ACCENT), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(button, lv_color_hex(COLOR_BUTTON_DISABLED),
                              LV_PART_MAIN | LV_STATE_DISABLED);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_DISABLED);
    lv_obj_set_style_border_width(button, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(button, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_all(button, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(button, 0, LV_PART_MAIN);

    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(COLOR_TEXT), LV_PART_MAIN);
    lv_obj_center(label);

    if (callback != NULL) {
        lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, NULL);
    }
    if (label_out != NULL) {
        *label_out = label;
    }
    return button;
}

static void button_set_enabled(lv_obj_t *button, lv_obj_t *label, bool enabled, const char *text)
{
    if (text != NULL) {
        label_set_text(label, text);
    }
    if (enabled) {
        lv_obj_remove_state(button, LV_STATE_DISABLED);
        lv_obj_set_style_text_color(label, lv_color_hex(COLOR_TEXT), LV_PART_MAIN);
    } else {
        lv_obj_add_state(button, LV_STATE_DISABLED);
        lv_obj_set_style_text_color(label, lv_color_hex(COLOR_TEXT_DISABLED), LV_PART_MAIN);
    }
}

static const char *wifi_state_text(wifi_manager_state_t state)
{
    switch (state) {
    case WIFI_MGR_STATE_STARTING:
        return "Starting...";
    case WIFI_MGR_STATE_UNPROVISIONED:
        return "Not configured";
    case WIFI_MGR_STATE_PROVISIONING:
        return "Setup mode";
    case WIFI_MGR_STATE_CONNECTING:
        return "Connecting...";
    case WIFI_MGR_STATE_CONNECTED:
        return "Connected";
    case WIFI_MGR_STATE_DISCONNECTED:
        return "Disconnected";
    case WIFI_MGR_STATE_SETUP_FAILED:
        return "Setup failed";
    case WIFI_MGR_STATE_UNAVAILABLE:
    default:
        return "Unavailable";
    }
}

static uint32_t wifi_state_color(wifi_manager_state_t state)
{
    switch (state) {
    case WIFI_MGR_STATE_CONNECTED:
        return COLOR_GREEN;
    case WIFI_MGR_STATE_PROVISIONING:
    case WIFI_MGR_STATE_CONNECTING:
    case WIFI_MGR_STATE_DISCONNECTED:
        return COLOR_YELLOW;
    case WIFI_MGR_STATE_SETUP_FAILED:
    case WIFI_MGR_STATE_UNAVAILABLE:
        return COLOR_RED;
    case WIFI_MGR_STATE_STARTING:
    case WIFI_MGR_STATE_UNPROVISIONED:
    default:
        return COLOR_MUTED;
    }
}

static const char *wifi_button_text(wifi_manager_state_t state)
{
    switch (state) {
    case WIFI_MGR_STATE_STARTING:
        return "Starting Wi-Fi...";
    case WIFI_MGR_STATE_UNAVAILABLE:
        return "Wi-Fi unavailable";
    case WIFI_MGR_STATE_PROVISIONING:
        return "Show Setup";
    case WIFI_MGR_STATE_SETUP_FAILED:
        return "Try Again";
    case WIFI_MGR_STATE_CONNECTED:
        return "Change Wi-Fi";
    default:
        return "Set up Wi-Fi";
    }
}

static bool wifi_button_enabled(wifi_manager_state_t state)
{
    return state != WIFI_MGR_STATE_STARTING && state != WIFI_MGR_STATE_UNAVAILABLE;
}

static void hide_setup_modal(void)
{
    if (s_modal_overlay == NULL) {
        return;
    }
    lv_obj_set_hidden(s_modal_overlay, true);
    s_modal_visible = false;
}

static void show_setup_modal(const wifi_manager_status_t *status)
{
    if (s_modal_overlay == NULL) {
        return;
    }
    label_set_text(s_modal_ssid, status->ap_ssid[0] ? status->ap_ssid : "-");
    label_set_text(s_modal_pop, status->pop[0] ? status->pop : "-");
    label_set_text(s_modal_message, status->setup_failed ? status->message : "");
    lv_obj_set_hidden(s_modal_message, !status->setup_failed);
    lv_obj_set_hidden(s_modal_overlay, false);
    lv_obj_move_foreground(s_modal_overlay);
    s_modal_visible = true;
}

static void setup_modal_hide_cb(lv_event_t *event)
{
    (void)event;
    hide_setup_modal();
}

static void setup_modal_cancel_cb(lv_event_t *event)
{
    (void)event;
    /* Provisioning may have replaced the station config in RAM. A restart is
     * the simplest reliable way to leave setup mode and reload saved settings. */
    esp_restart();
}

static void wifi_setup_clicked_cb(lv_event_t *event)
{
    (void)event;

    wifi_manager_status_t status;
    wifi_manager_get_status(&status);
    if (status.state == WIFI_MGR_STATE_PROVISIONING) {
        show_setup_modal(&status);
        return;
    }

    esp_err_t err = wifi_manager_start_setup();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not start Wi-Fi setup: %s", esp_err_to_name(err));
    }
}

static void brightness_changed_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    int value = (int)lv_slider_get_value(s_brightness_slider);

    if (code == LV_EVENT_VALUE_CHANGED) {
        char text[8];
        snprintf(text, sizeof(text), "%d%%", value);
        label_set_text(s_brightness_label, text);
        esp_err_t err = bsp_display_brightness_set(value);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Could not set brightness: %s", esp_err_to_name(err));
        }
    } else if (code == LV_EVENT_RELEASED) {
        app_settings_set_brightness((uint8_t)value);
    }
}

static void ota_clicked_cb(lv_event_t *event)
{
    (void)event;

    esp_err_t err = ota_manager_start();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not start OTA: %s", esp_err_to_name(err));
    }
}

static void update_clock_ui(void)
{
    time_t now = time(NULL);
    struct tm local_time;
    localtime_r(&now, &local_time);

    char clock_text[16] = "--:--";
    char date_text[32] = "Waiting for time";

    if (now > 1700000000) {
        strftime(clock_text, sizeof(clock_text), "%H:%M", &local_time);
        strftime(date_text, sizeof(date_text), "%a %d %b", &local_time);
    }

    label_set_text(s_clock_label, clock_text);
    label_set_text(s_date_label, date_text);
}

static void update_wifi_ui(void)
{
    wifi_manager_status_t status;
    wifi_manager_get_status(&status);

    bool state_changed = status.state != s_last_wifi_state;
    uint32_t color = wifi_state_color(status.state);

    if (state_changed) {
        lv_obj_set_style_bg_color(s_top_wifi_dot, lv_color_hex(color), LV_PART_MAIN);
        lv_obj_set_style_bg_color(s_wifi_card_dot, lv_color_hex(color), LV_PART_MAIN);
        label_set_text(s_top_wifi_label, wifi_state_text(status.state));
        label_set_text(s_wifi_card_status, wifi_state_text(status.state));
        button_set_enabled(s_wifi_button, s_wifi_button_label,
                           wifi_button_enabled(status.state),
                           wifi_button_text(status.state));
        lv_obj_set_style_text_color(s_wifi_message,
                                    lv_color_hex((status.state == WIFI_MGR_STATE_SETUP_FAILED ||
                                                  status.state == WIFI_MGR_STATE_UNAVAILABLE)
                                                     ? COLOR_RED
                                                     : COLOR_MUTED),
                                    LV_PART_MAIN);
        lv_obj_set_style_text_color(s_wifi_card_status,
                                    lv_color_hex(status.state == WIFI_MGR_STATE_UNPROVISIONED ? COLOR_MUTED
                                                                                              : COLOR_TEXT),
                                    LV_PART_MAIN);
    }

    if (status.state == WIFI_MGR_STATE_PROVISIONING) {
        if (s_last_wifi_state != WIFI_MGR_STATE_PROVISIONING && !s_modal_visible) {
            show_setup_modal(&status);
        }
    } else if (s_modal_visible) {
        hide_setup_modal();
    }

    if (status.state == WIFI_MGR_STATE_PROVISIONING) {
        label_set_text(s_wifi_caption1, "Setup network");
        label_set_text(s_wifi_value1, status.ap_ssid[0] ? status.ap_ssid : "-");
        label_set_text(s_wifi_caption2, "Proof of possession");
        label_set_text(s_wifi_value2, status.pop[0] ? status.pop : "-");
        label_set_text(s_modal_message, status.setup_failed ? status.message : "");
        lv_obj_set_hidden(s_modal_message, !status.setup_failed);
    } else {
        label_set_text(s_wifi_caption1, "Network");
        label_set_text(s_wifi_value1, status.ssid[0] ? status.ssid : "Not connected");
        label_set_text(s_wifi_caption2, "IP address");
        label_set_text(s_wifi_value2, status.ip[0] ? status.ip : "-");
    }

    const char *message = status.message;
    if (message[0] == '\0') {
        switch (status.state) {
        case WIFI_MGR_STATE_STARTING:
            message = "Starting Wi-Fi...";
            break;
        case WIFI_MGR_STATE_UNPROVISIONED:
            message = "Tap Set up Wi-Fi to connect.";
            break;
        case WIFI_MGR_STATE_CONNECTED:
            message = "Connected to your network.";
            break;
        default:
            break;
        }
    }
    label_set_text(s_wifi_message, message);

    s_last_wifi_state = status.state;
}

static void update_ota_ui(void)
{
    ota_manager_status_t status;
    ota_manager_get_status(&status);

    bool state_changed = status.state != s_last_ota_state;

    if (state_changed) {
        bool show_progress = status.state == OTA_MANAGER_STATE_RUNNING ||
                             status.state == OTA_MANAGER_STATE_SUCCESS;
        if (show_progress) {
            lv_obj_set_hidden(s_ota_progress, false);
        } else {
            lv_obj_set_hidden(s_ota_progress, true);
        }

        bool enabled = ota_manager_url_configured() &&
                       (status.state == OTA_MANAGER_STATE_IDLE ||
                        status.state == OTA_MANAGER_STATE_FAILED);
        button_set_enabled(s_ota_button, s_ota_button_label, enabled, "Check for Updates");

        lv_obj_set_style_text_color(s_ota_status_label,
                                    lv_color_hex(status.state == OTA_MANAGER_STATE_FAILED
                                                     ? COLOR_RED
                                                     : COLOR_MUTED),
                                    LV_PART_MAIN);
        s_last_ota_state = status.state;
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

    label_set_text(s_ota_status_label, status.message);
}

static void ui_tick_cb(lv_timer_t *timer)
{
    (void)timer;
    update_clock_ui();
    update_wifi_ui();
    update_ota_ui();
}

static void create_top_bar(lv_obj_t *screen)
{
    lv_obj_t *bar = lv_obj_create(screen);
    lv_obj_set_scrollable(bar, false);
    lv_obj_set_pos(bar, 0, 0);
    lv_obj_set_size(bar, SCREEN_WIDTH, 88);
    lv_obj_set_style_bg_color(bar, lv_color_hex(COLOR_TOP_BAR), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(bar, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(bar, 0, LV_PART_MAIN);

    make_label(bar, "Tab5", 32, 19, &lv_font_montserrat_32, COLOR_TEXT);
    make_label(bar, "Starter Firmware", 123, 34, &lv_font_montserrat_16, COLOR_MUTED);

    lv_obj_t *pill = lv_obj_create(bar);
    lv_obj_set_scrollable(pill, false);
    lv_obj_set_pos(pill, 840, 23);
    lv_obj_set_size(pill, 210, 42);
    lv_obj_set_style_bg_color(pill, lv_color_hex(COLOR_PILL), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(pill, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(pill, 21, LV_PART_MAIN);
    lv_obj_set_style_pad_all(pill, 0, LV_PART_MAIN);

    s_top_wifi_dot = make_dot(pill, 18, 16, 10, COLOR_MUTED);
    s_top_wifi_label = make_label(pill, "Starting...", 36, 10,
                                  &lv_font_montserrat_16, COLOR_TEXT);

    s_clock_label = make_label(bar, "--:--", 1072, 9, &lv_font_montserrat_28, COLOR_TEXT);
    lv_obj_set_width(s_clock_label, 176);
    lv_obj_set_style_text_align(s_clock_label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);

    s_date_label = make_label(bar, "Waiting for time", 1072, 48, &lv_font_montserrat_14, COLOR_MUTED);
    lv_obj_set_width(s_date_label, 176);
    lv_obj_set_style_text_align(s_date_label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
}

static void create_wifi_card(lv_obj_t *screen)
{
    lv_obj_t *card = make_card(screen, 32, 112, 384, 500);
    make_label(card, "Wi-Fi", 28, 24, &lv_font_montserrat_28, COLOR_TEXT);

    s_wifi_card_dot = make_dot(card, 28, 86, 12, COLOR_MUTED);
    s_wifi_card_status = make_label(card, "Starting...", 48, 79,
                                    &lv_font_montserrat_20, COLOR_TEXT);

    s_wifi_caption1 = make_label(card, "Network", 28, 132,
                                 &lv_font_montserrat_14, COLOR_MUTED);
    s_wifi_value1 = make_label(card, "-", 28, 154, &lv_font_montserrat_20, COLOR_TEXT);
    lv_obj_set_width(s_wifi_value1, 328);
    lv_label_set_long_mode(s_wifi_value1, LV_LABEL_LONG_DOT);

    s_wifi_caption2 = make_label(card, "IP address", 28, 210,
                                 &lv_font_montserrat_14, COLOR_MUTED);
    s_wifi_value2 = make_label(card, "-", 28, 232, &lv_font_montserrat_20, COLOR_TEXT);
    lv_obj_set_width(s_wifi_value2, 328);
    lv_label_set_long_mode(s_wifi_value2, LV_LABEL_LONG_DOT);

    s_wifi_message = make_label(card, "Starting Wi-Fi...", 28, 292,
                                &lv_font_montserrat_16, COLOR_MUTED);
    lv_obj_set_width(s_wifi_message, 328);
    lv_label_set_long_mode(s_wifi_message, LV_LABEL_LONG_WRAP);

    s_wifi_button = make_button(card, "Starting Wi-Fi...", 28, 420, 328, 56,
                                wifi_setup_clicked_cb, &s_wifi_button_label);
    button_set_enabled(s_wifi_button, s_wifi_button_label, false, NULL);
}

static void create_display_card(lv_obj_t *screen, uint8_t initial_brightness)
{
    lv_obj_t *card = make_card(screen, 448, 112, 384, 500);
    make_label(card, "Display", 28, 24, &lv_font_montserrat_28, COLOR_TEXT);
    make_label(card, "Screen brightness", 28, 66, &lv_font_montserrat_16, COLOR_MUTED);

    char value_text[8];
    snprintf(value_text, sizeof(value_text), "%u%%", initial_brightness);
    s_brightness_label = make_label(card, value_text, 28, 135,
                                    &lv_font_montserrat_48, COLOR_TEXT);

    s_brightness_slider = lv_slider_create(card);
    lv_obj_set_pos(s_brightness_slider, 28, 252);
    lv_obj_set_size(s_brightness_slider, 328, 16);
    lv_slider_set_range(s_brightness_slider, 5, 100);
    lv_slider_set_value(s_brightness_slider, initial_brightness, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_brightness_slider, lv_color_hex(0x2b3543), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_brightness_slider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_brightness_slider, lv_color_hex(COLOR_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_brightness_slider, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_brightness_slider, lv_color_hex(COLOR_TEXT), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s_brightness_slider, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_add_event_cb(s_brightness_slider, brightness_changed_cb,
                        LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_brightness_slider, brightness_changed_cb,
                        LV_EVENT_RELEASED, NULL);

    lv_obj_t *note = make_label(card,
                                "Drag the slider to adjust the backlight. "
                                "The setting is saved when you let go.",
                                28, 302, &lv_font_montserrat_16, COLOR_MUTED);
    lv_obj_set_width(note, 328);
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
}

static void create_ota_card(lv_obj_t *screen)
{
    lv_obj_t *card = make_card(screen, 864, 112, 384, 500);
    make_label(card, "Firmware", 28, 24, &lv_font_montserrat_28, COLOR_TEXT);

    char version_text[48];
    snprintf(version_text, sizeof(version_text), "Version v%s",
             esp_app_get_description()->version);
    s_ota_version_label = make_label(card, version_text, 28, 80,
                                     &lv_font_montserrat_20, COLOR_TEXT);

    s_ota_source_label = make_label(card, "", 28, 126,
                                    &lv_font_montserrat_14, COLOR_MUTED);
    lv_obj_set_width(s_ota_source_label, 328);
    lv_label_set_long_mode(s_ota_source_label, LV_LABEL_LONG_WRAP);
    label_set_text(s_ota_source_label, ota_manager_url_configured()
                                           ? "OTA image URL is configured."
                                           : "No OTA image URL configured.");

    s_ota_status_label = make_label(card, "Ready.", 28, 186,
                                    &lv_font_montserrat_16, COLOR_MUTED);
    lv_obj_set_width(s_ota_status_label, 328);
    lv_label_set_long_mode(s_ota_status_label, LV_LABEL_LONG_WRAP);

    s_ota_progress = lv_bar_create(card);
    lv_obj_set_pos(s_ota_progress, 28, 354);
    lv_obj_set_size(s_ota_progress, 328, 12);
    lv_bar_set_range(s_ota_progress, 0, 100);
    lv_bar_set_value(s_ota_progress, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_ota_progress, lv_color_hex(0x2b3543), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_ota_progress, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_ota_progress, lv_color_hex(COLOR_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_ota_progress, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_hidden(s_ota_progress, true);

    s_ota_button = make_button(card, "Check for Updates", 28, 420, 328, 56,
                               ota_clicked_cb, &s_ota_button_label);
    button_set_enabled(s_ota_button, s_ota_button_label,
                       ota_manager_url_configured(), NULL);
}

static void create_setup_modal(void)
{
    s_modal_overlay = lv_obj_create(lv_layer_top());
    lv_obj_set_scrollable(s_modal_overlay, false);
    lv_obj_set_clickable(s_modal_overlay, true);
    lv_obj_set_pos(s_modal_overlay, 0, 0);
    lv_obj_set_size(s_modal_overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(s_modal_overlay, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_modal_overlay, 190, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_modal_overlay, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_modal_overlay, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_modal_overlay, 0, LV_PART_MAIN);

    lv_obj_t *panel = lv_obj_create(s_modal_overlay);
    lv_obj_set_scrollable(panel, false);
    lv_obj_set_clickable(panel, true);
    lv_obj_set_size(panel, 840, 560);
    lv_obj_center(panel);
    lv_obj_set_style_bg_color(panel, lv_color_hex(COLOR_CARD), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(panel, lv_color_hex(COLOR_CARD_BORDER), LV_PART_MAIN);
    lv_obj_set_style_border_width(panel, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(panel, 24, LV_PART_MAIN);
    lv_obj_set_style_pad_all(panel, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(panel, 0, LV_PART_MAIN);

    make_label(panel, "Set up Wi-Fi", 40, 30, &lv_font_montserrat_32, COLOR_TEXT);

    lv_obj_t *intro = make_label(panel,
                                 "Connect your phone or computer to the setup network below, "
                                 "then open the Espressif ESP SoftAP Provisioning app.",
                                 40, 88, &lv_font_montserrat_16, COLOR_MUTED);
    lv_obj_set_width(intro, 760);
    lv_label_set_long_mode(intro, LV_LABEL_LONG_WRAP);

    make_label(panel, "Setup network", 40, 150, &lv_font_montserrat_14, COLOR_MUTED);
    s_modal_ssid = make_label(panel, "-", 40, 172, &lv_font_montserrat_28, COLOR_TEXT);

    make_label(panel, "Proof of possession (PoP)", 40, 228,
               &lv_font_montserrat_14, COLOR_MUTED);
    s_modal_pop = make_label(panel, "-", 40, 250, &lv_font_montserrat_20, COLOR_TEXT);

    lv_obj_t *instructions = make_label(panel,
                                        "In the app, choose this device, enter the PoP when prompted, "
                                        "and send your Wi-Fi credentials. Close hides this screen; "
                                        "use Show Setup to reopen it.",
                                        40, 312, &lv_font_montserrat_16, COLOR_MUTED);
    lv_obj_set_width(instructions, 760);
    lv_label_set_long_mode(instructions, LV_LABEL_LONG_WRAP);

    s_modal_message = make_label(panel, "", 40, 392, &lv_font_montserrat_16, COLOR_RED);
    lv_obj_set_width(s_modal_message, 760);
    lv_label_set_long_mode(s_modal_message, LV_LABEL_LONG_WRAP);
    lv_obj_set_hidden(s_modal_message, true);

    make_button(panel, "Close", 380, 476, 160, 56, setup_modal_hide_cb, NULL);
    make_button(panel, "Cancel & Restart", 560, 476, 240, 56,
                setup_modal_cancel_cb, NULL);
    lv_obj_set_hidden(s_modal_overlay, true);
    s_modal_visible = false;
}

void ui_init(uint8_t initial_brightness)
{
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_scrollable(screen, false);
    lv_obj_set_style_bg_color(screen, lv_color_hex(COLOR_BG), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(screen, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(screen, 0, LV_PART_MAIN);

    create_top_bar(screen);
    create_wifi_card(screen);
    create_display_card(screen, initial_brightness);
    create_ota_card(screen);

    lv_obj_t *footer = make_label(
        screen,
        "Wi-Fi setup uses the Espressif ESP SoftAP Provisioning app.  "
        "The OTA source is set in menuconfig.",
        32, 650, &lv_font_montserrat_14, COLOR_MUTED);
    lv_obj_set_width(footer, 1216);
    lv_obj_set_style_text_align(footer, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);

    create_setup_modal();

    update_clock_ui();
    update_wifi_ui();
    update_ota_ui();

    lv_timer_create(ui_tick_cb, 250, NULL);
}
