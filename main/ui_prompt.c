#include "ui_prompt.h"

#include "theme.h"
#include "ui_kit.h"

static lv_obj_t *s_overlay;
static lv_obj_t *s_textarea;
static lv_obj_t *s_keyboard;
static lv_obj_t *s_error;
static ui_prompt_save_cb_t s_save_cb;
static void *s_user_data;

void ui_prompt_close(void)
{
    if (s_overlay != NULL) {
        lv_obj_delete(s_overlay);
        s_overlay = NULL;
    }
    s_textarea = NULL;
    s_keyboard = NULL;
    s_error = NULL;
    s_save_cb = NULL;
    s_user_data = NULL;
}

bool ui_prompt_is_open(void)
{
    return s_overlay != NULL;
}

static void save_prompt(void)
{
    if (s_save_cb == NULL || s_textarea == NULL) {
        return;
    }
    const char *text = lv_textarea_get_text(s_textarea);
    if (s_save_cb(text, s_user_data)) {
        ui_prompt_close();
    } else if (s_error != NULL) {
        ui_label_set_i18n(s_error, STR_FILES_OP_FAILED);
        lv_obj_set_hidden(s_error, false);
    }
}

static void save_clicked(lv_event_t *event)
{
    (void)event;
    save_prompt();
}

static void cancel_clicked(lv_event_t *event)
{
    (void)event;
    ui_prompt_close();
}

static void keyboard_show_clicked(lv_event_t *event)
{
    (void)event;
    ui_keyboard_show(s_keyboard, s_textarea);
}

static void keyboard_event(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_READY) {
        save_prompt();
    } else if (code == LV_EVENT_CANCEL) {
        ui_keyboard_hide(s_keyboard);
    }
}

static void prompt_open(i18n_str_t title, const char *initial, ui_prompt_save_cb_t save_cb,
                        void *user_data, bool password, i18n_str_t save_label)
{
    ui_prompt_close();
    s_save_cb = save_cb;
    s_user_data = user_data;
    const theme_palette_t *theme = theme_palette();

    s_overlay = ui_overlay_create(lv_layer_top());
    lv_obj_t *panel = ui_modal_panel(s_overlay, 840, 240);
    lv_obj_align(panel, LV_ALIGN_TOP_MID, 0, 24);

    lv_obj_t *title_label = ui_label_i18n(panel, title, 20, theme->text);
    lv_obj_set_pos(title_label, 30, 18);

    s_textarea = lv_textarea_create(panel);
    ui_style_textarea(s_textarea);
    lv_textarea_set_one_line(s_textarea, true);
    lv_textarea_set_max_length(s_textarea, 255);
    lv_textarea_set_text(s_textarea, initial != NULL ? initial : "");
    lv_obj_set_size(s_textarea, 780, 56);
    lv_obj_set_pos(s_textarea, 30, 64);
    lv_obj_set_style_text_font(s_textarea, ui_font(20), LV_PART_MAIN);
    lv_textarea_set_password_mode(s_textarea, password);
    lv_obj_add_event_cb(s_textarea, keyboard_show_clicked, LV_EVENT_CLICKED, NULL);

    s_error = ui_label(panel, "", 14, theme->danger);
    lv_obj_set_pos(s_error, 30, 128);
    lv_obj_set_hidden(s_error, true);

    lv_obj_t *cancel = ui_button_i18n(panel, STR_FILES_CANCEL, 160, 48,
                                      UI_BUTTON_SECONDARY, cancel_clicked, NULL);
    lv_obj_set_pos(cancel, 460, 174);
    lv_obj_t *save = ui_button_i18n(panel, save_label, 170, 48, UI_BUTTON_PRIMARY,
                                    save_clicked, NULL);
    lv_obj_set_pos(save, 640, 174);
    lv_obj_t *keyboard_button =
        ui_button_icon(panel, LV_SYMBOL_KEYBOARD, 48, 48, UI_BUTTON_SECONDARY,
                       keyboard_show_clicked, NULL);
    lv_obj_set_pos(keyboard_button, 30, 174);

    lv_obj_t *keyboard = lv_keyboard_create(s_overlay);
    s_keyboard = keyboard;
    ui_style_keyboard(keyboard);
    lv_obj_set_size(keyboard, LV_PCT(100), 330);
    lv_obj_align(keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(keyboard, s_textarea);
    lv_keyboard_set_mode(keyboard, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_obj_add_event_cb(keyboard, keyboard_event, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(keyboard, keyboard_event, LV_EVENT_CANCEL, NULL);
    ui_keyboard_bind(keyboard, s_textarea);
}

void ui_prompt_open(i18n_str_t title, const char *initial, ui_prompt_save_cb_t save_cb,
                    void *user_data)
{
    prompt_open(title, initial, save_cb, user_data, false, STR_SAVE);
}

void ui_prompt_open_password(i18n_str_t title, const char *initial,
                             ui_prompt_save_cb_t save_cb, void *user_data)
{
    prompt_open(title, initial, save_cb, user_data, true, STR_WIFI_CONNECT);
}
