#include "app_print.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "app_settings.h"
#include "print_service.h"
#include "theme.h"
#include "ui_kit.h"
#include "ui_prompt.h"
#include "usb_printer.h"

static bool s_print_available;
static int s_tab;
static char s_address[256];
static char s_last_file[256];

static lv_obj_t *s_state_label;
static lv_obj_t *s_detail_label;
static lv_obj_t *s_tab_buttons[2];
static lv_obj_t *s_network_page;
static lv_obj_t *s_usb_page;
static lv_obj_t *s_network_address;
static lv_obj_t *s_network_configure;
static lv_obj_t *s_network_test;
static lv_obj_t *s_network_file;
static lv_obj_t *s_usb_status;
static lv_obj_t *s_usb_test;
static lv_obj_t *s_usb_file;

static void update_print_ui(void);
static void update_tabs(void);

static bool address_prompt_save(const char *text, void *user_data)
{
    (void)user_data;
    if (text == NULL || strlen(text) >= sizeof(s_address)) {
        return false;
    }
    if (text[0] != '\0' && !print_service_validate_address(text)) {
        return false;
    }
    snprintf(s_address, sizeof(s_address), "%s", text);
    app_settings_set_string("printer_addr", s_address);
    update_print_ui();
    return true;
}

static bool network_file_prompt_save(const char *text, void *user_data)
{
    (void)user_data;
    if (text == NULL || text[0] == '\0' || strlen(text) >= sizeof(s_last_file) ||
        s_address[0] == '\0' || !s_print_available ||
        print_service_is_busy()) {
        return false;
    }
    snprintf(s_last_file, sizeof(s_last_file), "%s", text);
    return print_service_print_network(s_address, text, false);
}

static bool usb_file_prompt_save(const char *text, void *user_data)
{
    (void)user_data;
    if (text == NULL || text[0] == '\0' || strlen(text) >= sizeof(s_last_file) ||
        !s_print_available || print_service_is_busy() || !usb_printer_is_ready()) {
        return false;
    }
    snprintf(s_last_file, sizeof(s_last_file), "%s", text);
    return print_service_print_usb(text, false);
}

static void configure_clicked(lv_event_t *event)
{
    (void)event;
    if (!s_print_available || print_service_is_busy()) {
        return;
    }
    ui_prompt_open(STR_PRINT_ADDRESS, s_address, address_prompt_save, NULL);
}

static void network_test_clicked(lv_event_t *event)
{
    (void)event;
    if (s_print_available && !print_service_is_busy() && s_address[0] != '\0') {
        print_service_print_network(s_address, NULL, true);
    }
}

static void network_file_clicked(lv_event_t *event)
{
    (void)event;
    if (s_print_available && !print_service_is_busy() && s_address[0] != '\0') {
        ui_prompt_open(STR_PRINT_FILE_PATH, s_last_file, network_file_prompt_save, NULL);
    }
}

static void usb_test_clicked(lv_event_t *event)
{
    (void)event;
    if (s_print_available && !print_service_is_busy() && usb_printer_is_ready()) {
        print_service_print_usb(NULL, true);
    }
}

static void usb_file_clicked(lv_event_t *event)
{
    (void)event;
    if (s_print_available && !print_service_is_busy() && usb_printer_is_ready()) {
        ui_prompt_open(STR_PRINT_FILE_PATH, s_last_file, usb_file_prompt_save, NULL);
    }
}

static void tab_clicked(lv_event_t *event)
{
    s_tab = (int)(intptr_t)lv_event_get_user_data(event);
    update_tabs();
}

static void update_tabs(void)
{
    if (s_network_page == NULL || s_usb_page == NULL) {
        return;
    }
    lv_obj_set_hidden(s_network_page, s_tab != 0);
    lv_obj_set_hidden(s_usb_page, s_tab != 1);
    const theme_palette_t *theme = theme_palette();
    for (int i = 0; i < 2; ++i) {
        lv_obj_t *button = s_tab_buttons[i];
        if (button == NULL) {
            continue;
        }
        bool active = i == s_tab;
        lv_obj_set_style_bg_color(button,
                                  lv_color_hex(active ? theme->accent : theme->panel),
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
}

static void update_print_ui(void)
{
    if (s_state_label == NULL) {
        return;
    }
    const theme_palette_t *theme = theme_palette();
    bool busy = print_service_is_busy();
    print_state_t state = print_service_state();

    i18n_str_t state_text;
    uint32_t state_color;
    if (!s_print_available) {
        state_text = STR_PRINT_UNAVAILABLE;
        state_color = theme->danger;
    } else {
        switch (state) {
        case PRINT_STATE_BUSY:
            state_text = STR_PRINT_BUSY;
            state_color = theme->warning;
            break;
        case PRINT_STATE_SUCCESS:
            state_text = STR_PRINT_SUCCESS;
            state_color = theme->success;
            break;
        case PRINT_STATE_ERROR:
            state_text = STR_PRINT_ERROR;
            state_color = theme->danger;
            break;
        default:
            state_text = STR_PRINT_IDLE;
            state_color = theme->muted;
            break;
        }
    }
    ui_label_set_i18n(s_state_label, state_text);
    lv_obj_set_style_text_color(s_state_label, lv_color_hex(state_color), LV_PART_MAIN);

    char status[192];
    print_service_get_status(status, sizeof(status));
    if (!s_print_available) {
        snprintf(status, sizeof(status), "%s", i18n(STR_PRINT_UNAVAILABLE));
    }
    ui_label_set_text(s_detail_label, status);

    bool configured = s_address[0] != '\0';
    if (configured) {
        ui_label_set_text(s_network_address, s_address);
        lv_obj_set_style_text_color(s_network_address, lv_color_hex(theme->text), LV_PART_MAIN);
    } else {
        ui_label_set_i18n(s_network_address, STR_PRINT_NOT_CONFIGURED);
        lv_obj_set_style_text_color(s_network_address, lv_color_hex(theme->muted),
                                    LV_PART_MAIN);
    }
    ui_button_set_enabled(s_network_configure, s_print_available && !busy);
    ui_button_set_enabled(s_network_test, s_print_available && !busy && configured);
    ui_button_set_enabled(s_network_file, s_print_available && !busy && configured);

    char usb_status[128];
    usb_printer_get_status(usb_status, sizeof(usb_status));
    ui_label_set_text(s_usb_status, usb_status);
    bool usb_ready = usb_printer_is_ready();
    lv_obj_set_style_text_color(s_usb_status,
                                lv_color_hex(usb_ready ? theme->success : theme->muted),
                                LV_PART_MAIN);
    ui_button_set_enabled(s_usb_test, s_print_available && !busy && usb_ready);
    ui_button_set_enabled(s_usb_file, s_print_available && !busy && usb_ready);
}

static lv_obj_t *make_page(lv_obj_t *root)
{
    lv_obj_t *page = lv_obj_create(root);
    lv_obj_remove_style_all(page);
    lv_obj_set_width(page, LV_PCT(100));
    lv_obj_set_flex_grow(page, 1);
    lv_obj_set_scrollable(page, false);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(page, 10, LV_PART_MAIN);
    return page;
}

static void make_network_page(lv_obj_t *root)
{
    const theme_palette_t *theme = theme_palette();
    s_network_page = make_page(root);
    lv_obj_t *card = ui_card(s_network_page);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(card, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(card, 8, LV_PART_MAIN);

    ui_label_i18n(card, STR_PRINT_ADDRESS, 14, theme->muted);
    s_network_address = ui_label(card, "", 18, theme->text);
    lv_obj_set_width(s_network_address, LV_PCT(100));
    lv_label_set_long_mode(s_network_address, LV_LABEL_LONG_DOT);

    lv_obj_t *buttons = lv_obj_create(card);
    lv_obj_remove_style_all(buttons);
    lv_obj_set_width(buttons, LV_PCT(100));
    lv_obj_set_height(buttons, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(buttons, false);
    lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(buttons, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(buttons, 8, LV_PART_MAIN);
    s_network_configure = ui_button_i18n(buttons, STR_PRINT_CONFIGURE, 190, 44,
                                         UI_BUTTON_SECONDARY, configure_clicked, NULL);
    s_network_test = ui_button_i18n(buttons, STR_PRINT_TEST, 170, 44, UI_BUTTON_PRIMARY,
                                    network_test_clicked, NULL);
    s_network_file = ui_button_i18n(buttons, STR_PRINT_FILE, 150, 44, UI_BUTTON_SECONDARY,
                                    network_file_clicked, NULL);

    lv_obj_t *format_note = ui_label_i18n(card, STR_PRINT_FORMAT_NOTE, 14, theme->muted);
    lv_obj_set_width(format_note, LV_PCT(100));
    lv_label_set_long_mode(format_note, LV_LABEL_LONG_WRAP);
    lv_obj_t *address_note = ui_label_i18n(card, STR_PRINT_ADDRESS_HINT, 14, theme->muted);
    lv_obj_set_width(address_note, LV_PCT(100));
    lv_label_set_long_mode(address_note, LV_LABEL_LONG_WRAP);
}

static void make_usb_page(lv_obj_t *root)
{
    const theme_palette_t *theme = theme_palette();
    s_usb_page = make_page(root);
    lv_obj_t *card = ui_card(s_usb_page);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(card, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_row(card, 8, LV_PART_MAIN);

    ui_label_i18n(card, STR_PRINT_USB, 14, theme->muted);
    s_usb_status = ui_label(card, "", 18, theme->muted);
    lv_obj_set_width(s_usb_status, LV_PCT(100));
    lv_label_set_long_mode(s_usb_status, LV_LABEL_LONG_DOT);

    lv_obj_t *buttons = lv_obj_create(card);
    lv_obj_remove_style_all(buttons);
    lv_obj_set_width(buttons, LV_PCT(100));
    lv_obj_set_height(buttons, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(buttons, false);
    lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(buttons, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(buttons, 8, LV_PART_MAIN);
    s_usb_test = ui_button_i18n(buttons, STR_PRINT_TEST, 170, 44, UI_BUTTON_PRIMARY,
                                usb_test_clicked, NULL);
    s_usb_file = ui_button_i18n(buttons, STR_PRINT_FILE, 150, 44, UI_BUTTON_SECONDARY,
                                usb_file_clicked, NULL);

    lv_obj_t *note = ui_label_i18n(card, STR_PRINT_USB_NOTE, 14, theme->muted);
    lv_obj_set_width(note, LV_PCT(100));
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
}

lv_obj_t *app_print_create(lv_obj_t *parent)
{
    const theme_palette_t *theme = theme_palette();
    ui_prompt_close();
    s_print_available = print_service_init();
    if (!app_settings_get_string("printer_addr", s_address, sizeof(s_address)) ||
        (s_address[0] != '\0' && !print_service_validate_address(s_address))) {
        s_address[0] = '\0';
    }
    s_state_label = NULL;
    s_detail_label = NULL;
    s_tab_buttons[0] = NULL;
    s_tab_buttons[1] = NULL;
    s_network_page = NULL;
    s_usb_page = NULL;
    s_network_address = NULL;
    s_network_configure = NULL;
    s_network_test = NULL;
    s_network_file = NULL;
    s_usb_status = NULL;
    s_usb_test = NULL;
    s_usb_file = NULL;
    s_tab = 0;

    lv_obj_t *root = lv_obj_create(parent);
    ui_apply_screen(root);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_scrollable(root, false);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);

    s_state_label = ui_label(root, "", 18, theme->muted);
    s_detail_label = ui_label(root, "", 14, theme->muted);
    lv_obj_set_width(s_detail_label, LV_PCT(100));
    lv_label_set_long_mode(s_detail_label, LV_LABEL_LONG_DOT);

    lv_obj_t *tabs = lv_obj_create(root);
    lv_obj_remove_style_all(tabs);
    lv_obj_set_width(tabs, LV_PCT(100));
    lv_obj_set_height(tabs, 40);
    lv_obj_set_scrollable(tabs, false);
    lv_obj_set_flex_flow(tabs, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(tabs, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(tabs, 8, LV_PART_MAIN);
    s_tab_buttons[0] = ui_button_i18n(tabs, STR_PRINT_NETWORK, 160, 38,
                                      UI_BUTTON_SECONDARY, tab_clicked,
                                      (void *)(intptr_t)0);
    s_tab_buttons[1] = ui_button_i18n(tabs, STR_PRINT_USB, 160, 38, UI_BUTTON_SECONDARY,
                                      tab_clicked, (void *)(intptr_t)1);

    make_network_page(root);
    make_usb_page(root);
    update_tabs();
    update_print_ui();
    return root;
}

void app_print_tick(void)
{
    update_print_ui();
}

void app_print_close(void)
{
    ui_prompt_close();
    s_state_label = NULL;
    s_detail_label = NULL;
    s_tab_buttons[0] = NULL;
    s_tab_buttons[1] = NULL;
    s_network_page = NULL;
    s_usb_page = NULL;
    s_network_address = NULL;
    s_network_configure = NULL;
    s_network_test = NULL;
    s_network_file = NULL;
    s_usb_status = NULL;
    s_usb_test = NULL;
    s_usb_file = NULL;
}
