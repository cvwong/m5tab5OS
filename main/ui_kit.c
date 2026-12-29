#include "ui_kit.h"

#include <string.h>
#include <strings.h>

#include "esp_log.h"
#include "keyboard_service.h"
#include "standby.h"
#include "theme.h"

#define TAG "ui_kit"
#define UI_KEYBOARD_TRACK_MAX 8

static lv_obj_t *s_active_textarea;
static lv_obj_t *s_active_keyboard;
static lv_timer_t *s_physical_keyboard_timer;
static lv_obj_t *s_keyboards[UI_KEYBOARD_TRACK_MAX];
static bool s_physical_was_connected;

static void keyboard_textarea_clicked(lv_event_t *event);
static void keyboard_textarea_deleted(lv_event_t *event);

static void label_setup(lv_obj_t *label, const lv_font_t *font, uint32_t color)
{
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
}

void ui_apply_screen(lv_obj_t *obj)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_set_style_bg_color(obj, lv_color_hex(theme->bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
}

lv_obj_t *ui_label(lv_obj_t *parent, const char *text, int font_size, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    label_setup(label, ui_font(font_size), color);
    return label;
}

lv_obj_t *ui_label_i18n(lv_obj_t *parent, i18n_str_t text, int font_size, uint32_t color)
{
    return ui_label(parent, i18n(text), font_size, color);
}

lv_obj_t *ui_icon(lv_obj_t *parent, const char *symbol, int font_size, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, symbol);
    label_setup(label, ui_symbol_font(font_size), color);
    return label;
}

void ui_label_set_text(lv_obj_t *label, const char *text)
{
    const char *current = lv_label_get_text(label);
    if (current == NULL || strcmp(current, text) != 0) {
        lv_label_set_text(label, text);
    }
}

void ui_label_set_i18n(lv_obj_t *label, i18n_str_t text)
{
    ui_label_set_text(label, i18n(text));
}

static void button_style(lv_obj_t *button, ui_button_style_t style)
{
    const theme_palette_t *theme = theme_palette();
    uint32_t bg = theme->accent;
    uint32_t fg = theme->on_accent;

    if (style == UI_BUTTON_SECONDARY) {
        bg = theme->panel_alt;
        fg = theme->text;
    } else if (style == UI_BUTTON_GHOST) {
        bg = theme->panel;
        fg = theme->accent;
    } else if (style == UI_BUTTON_DANGER) {
        bg = theme->danger;
        fg = theme->on_accent;
    }

    lv_obj_set_style_bg_color(button, lv_color_hex(bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(button, (style == UI_BUTTON_GHOST) ? LV_OPA_TRANSP : LV_OPA_COVER,
                            LV_PART_MAIN);
    lv_obj_set_style_bg_color(button, lv_color_hex(theme->panel_alt),
                              LV_PART_MAIN | LV_STATE_DISABLED);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_PART_MAIN | LV_STATE_DISABLED);
    lv_obj_set_style_border_color(button, lv_color_hex(theme->border), LV_PART_MAIN);
    lv_obj_set_style_border_width(button, style == UI_BUTTON_SECONDARY ? 1 : 0, LV_PART_MAIN);
    lv_obj_set_style_text_color(button, lv_color_hex(fg), LV_PART_MAIN);
}

static lv_obj_t *button_create(lv_obj_t *parent, lv_coord_t width, lv_coord_t height,
                               ui_button_style_t style, lv_event_cb_t callback, void *user_data)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_scrollable(button, false);
    lv_obj_set_size(button, width, height);
    lv_obj_set_style_radius(button, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(button, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_ver(button, 6, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(button, 0, LV_PART_MAIN);
    button_style(button, style);
    if (callback != NULL) {
        lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, user_data);
    }
    return button;
}

static lv_obj_t *button_add_label(lv_obj_t *button, const char *text, bool symbol)
{
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    uint32_t color = lv_color_to_u32(lv_obj_get_style_text_color(button, LV_PART_MAIN));
    if (symbol) {
        label_setup(label, ui_symbol_font(20), color);
    } else {
        label_setup(label, ui_font(16), color);
    }
    lv_obj_center(label);
    return label;
}

lv_obj_t *ui_button(lv_obj_t *parent, const char *text, lv_coord_t width, lv_coord_t height,
                    ui_button_style_t style, lv_event_cb_t callback, void *user_data)
{
    lv_obj_t *button = button_create(parent, width, height, style, callback, user_data);
    button_add_label(button, text, false);
    return button;
}

lv_obj_t *ui_button_i18n(lv_obj_t *parent, i18n_str_t text, lv_coord_t width,
                         lv_coord_t height, ui_button_style_t style, lv_event_cb_t callback,
                         void *user_data)
{
    return ui_button(parent, i18n(text), width, height, style, callback, user_data);
}

lv_obj_t *ui_button_icon(lv_obj_t *parent, const char *symbol, lv_coord_t width,
                         lv_coord_t height, ui_button_style_t style, lv_event_cb_t callback,
                         void *user_data)
{
    lv_obj_t *button = button_create(parent, width, height, style, callback, user_data);
    button_add_label(button, symbol, true);
    return button;
}

lv_obj_t *ui_button_label(lv_obj_t *button)
{
    return button != NULL ? lv_obj_get_child(button, 0) : NULL;
}

void ui_button_set_text(lv_obj_t *button, const char *text)
{
    lv_obj_t *label = ui_button_label(button);
    if (label != NULL) {
        ui_label_set_text(label, text);
    }
}

void ui_button_set_text_i18n(lv_obj_t *button, i18n_str_t text)
{
    ui_button_set_text(button, i18n(text));
}

void ui_button_set_enabled(lv_obj_t *button, bool enabled)
{
    if (enabled) {
        lv_obj_remove_state(button, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(button, LV_STATE_DISABLED);
    }
}

void ui_button_set_style(lv_obj_t *button, ui_button_style_t style)
{
    if (button == NULL) {
        return;
    }
    button_style(button, style);
    lv_obj_t *label = ui_button_label(button);
    if (label == NULL) {
        return;
    }
    const theme_palette_t *theme = theme_palette();
    uint32_t fg = theme->on_accent;
    if (style == UI_BUTTON_SECONDARY) {
        fg = theme->text;
    } else if (style == UI_BUTTON_GHOST) {
        fg = theme->accent;
    }
    lv_obj_set_style_text_color(label, lv_color_hex(fg), LV_PART_MAIN);
}

lv_obj_t *ui_panel(lv_obj_t *parent, uint32_t color)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *panel = lv_obj_create(parent);
    lv_obj_set_scrollable(panel, false);
    lv_obj_set_style_bg_color(panel, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(panel, lv_color_hex(theme->border), LV_PART_MAIN);
    lv_obj_set_style_border_width(panel, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(panel, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_all(panel, 14, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(panel, 0, LV_PART_MAIN);
    return panel;
}

lv_obj_t *ui_card(lv_obj_t *parent)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_scrollable(card, false);
    lv_obj_set_width(card, LV_PCT(100));
    lv_obj_set_height(card, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(card, lv_color_hex(theme->panel), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(card, lv_color_hex(theme->border), LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 18, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 18, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(card, 0, LV_PART_MAIN);
    return card;
}

lv_obj_t *ui_overlay_create(lv_obj_t *parent)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *overlay = lv_obj_create(parent);
    lv_obj_set_scrollable(overlay, false);
    lv_obj_set_clickable(overlay, true);
    lv_obj_set_pos(overlay, 0, 0);
    lv_obj_set_size(overlay, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(overlay, lv_color_hex(theme->scrim), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(overlay, 190, LV_PART_MAIN);
    lv_obj_set_style_border_width(overlay, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(overlay, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(overlay, 0, LV_PART_MAIN);
    return overlay;
}

lv_obj_t *ui_modal_panel(lv_obj_t *overlay, int width, int height)
{
    lv_obj_t *panel = ui_card(overlay);
    lv_obj_set_scrollable(panel, false);
    lv_obj_set_clickable(panel, true);
    lv_obj_set_size(panel, width, height);
    lv_obj_set_style_pad_all(panel, 0, LV_PART_MAIN);
    lv_obj_center(panel);
    return panel;
}

void ui_style_switch(lv_obj_t *object)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_set_style_bg_color(object, lv_color_hex(theme->border), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(object, lv_color_hex(theme->accent),
                              LV_PART_INDICATOR | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(object, lv_color_hex(theme->on_accent), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, LV_PART_KNOB);
}

void ui_style_slider(lv_obj_t *object)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_set_style_bg_color(object, lv_color_hex(theme->border), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(object, lv_color_hex(theme->accent), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(object, lv_color_hex(theme->text), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_radius(object, LV_RADIUS_CIRCLE, LV_PART_KNOB);
}

void ui_style_textarea(lv_obj_t *object)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_set_style_bg_color(object, lv_color_hex(theme->panel_alt), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(object, lv_color_hex(theme->border), LV_PART_MAIN);
    lv_obj_set_style_border_width(object, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(object, 10, LV_PART_MAIN);
    lv_obj_set_style_text_color(object, lv_color_hex(theme->text), LV_PART_MAIN);
    /*
     * LVGL's built-in theme is light, so its text caret is dark.  The app has
     * its own dark palette and overrides the textarea's text and background,
     * which would otherwise leave the caret dark-on-dark.  Style the caret
     * with the app's text colour and keep the blinking animation.
     */
    lv_obj_set_style_border_color(object, lv_color_hex(theme->text),
                                  LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(object, 2, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_side(object, LV_BORDER_SIDE_LEFT,
                                 LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_pad_left(object, -1, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_anim_duration(object, 400, LV_PART_CURSOR | LV_STATE_FOCUSED);

    lv_obj_add_event_cb(object, keyboard_textarea_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(object, keyboard_textarea_deleted, LV_EVENT_DELETE, NULL);
}

/*
 * Standard QWERTY on-screen keyboard maps.  LVGL's default map is already
 * QWERTY-ordered, but it mixes punctuation into the letter rows, which makes
 * the rows look unlike a regular keyboard.  These maps keep the letter rows
 * clean and move the extra characters onto the "1#" symbols page.
 *
 * "ABC", "abc" and "1#" are the mode-switch titles understood by LVGL's
 * keyboard handler.  LV_SYMBOL_* entries retain their built-in behaviour:
 * backspace, newline, hide (cancel), cursor movement and OK (ready).
 */
#define KB_KEY_WIDTH(width) (LV_BUTTONMATRIX_CTRL_POPOVER | (width))
#define KB_FN_WIDTH(width) (LV_KEYBOARD_CTRL_BUTTON_FLAGS | (width))
#define KB_CHECKED_WIDTH(width) (LV_BUTTONMATRIX_CTRL_CHECKED | (width))
#define KB_ARRAY_LEN(array) (sizeof(array) / sizeof((array)[0]))

static const char * const keyboard_map_lower[] = {
    "q", "w", "e", "r", "t", "y", "u", "i", "o", "p", LV_SYMBOL_BACKSPACE, "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", LV_SYMBOL_NEW_LINE, "\n",
    "ABC", "z", "x", "c", "v", "b", "n", "m", ",", ".", "\n",
    "1#", LV_SYMBOL_KEYBOARD, LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, ""
};

static const char * const keyboard_map_upper[] = {
    "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", LV_SYMBOL_BACKSPACE, "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", LV_SYMBOL_NEW_LINE, "\n",
    "abc", "Z", "X", "C", "V", "B", "N", "M", ",", ".", "\n",
    "1#", LV_SYMBOL_KEYBOARD, LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, ""
};

static const char * const keyboard_map_special[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", LV_SYMBOL_BACKSPACE, "\n",
    "abc", "-", "_", "=", "+", "/", "\\", "@", ":", ";", "\"", "'", "\n",
    "(", ")", "[", "]", "{", "}", "<", ">", "#", "$", "%", "&", "*", "\n",
    LV_SYMBOL_KEYBOARD, LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, "!", "?",
    ",", ".", ""
};

static const lv_buttonmatrix_ctrl_t keyboard_ctrl_text[] = {
    KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1),
    KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1),
    KB_CHECKED_WIDTH(2),
    KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1),
    KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1),
    KB_CHECKED_WIDTH(2),
    KB_FN_WIDTH(2), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1),
    KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1),
    KB_FN_WIDTH(2), KB_FN_WIDTH(2), KB_CHECKED_WIDTH(1), 6, KB_CHECKED_WIDTH(1),
    KB_FN_WIDTH(2)
};

static const lv_buttonmatrix_ctrl_t keyboard_ctrl_special[] = {
    KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1),
    KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1),
    KB_CHECKED_WIDTH(2),
    KB_FN_WIDTH(2), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1),
    KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1),
    KB_KEY_WIDTH(1), KB_KEY_WIDTH(1),
    KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1),
    KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1),
    KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1),
    KB_FN_WIDTH(2), KB_CHECKED_WIDTH(1), 6, KB_CHECKED_WIDTH(1), KB_FN_WIDTH(2),
    KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1), KB_KEY_WIDTH(1)
};

_Static_assert(KB_ARRAY_LEN(keyboard_map_lower) == KB_ARRAY_LEN(keyboard_ctrl_text) + 4,
               "lowercase keyboard map and control map size mismatch");
_Static_assert(KB_ARRAY_LEN(keyboard_map_upper) == KB_ARRAY_LEN(keyboard_ctrl_text) + 4,
               "uppercase keyboard map and control map size mismatch");
_Static_assert(KB_ARRAY_LEN(keyboard_map_special) == KB_ARRAY_LEN(keyboard_ctrl_special) + 4,
               "special keyboard map and control map size mismatch");

void ui_style_keyboard(lv_obj_t *object)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_set_style_bg_color(object, lv_color_hex(theme->panel), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(object, lv_color_hex(theme->border), LV_PART_MAIN);
    lv_obj_set_style_border_width(object, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(object, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(object, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_gap(object, 4, LV_PART_MAIN);
    lv_obj_set_style_bg_color(object, lv_color_hex(theme->panel_alt), LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_text_color(object, lv_color_hex(theme->text), LV_PART_ITEMS);
    lv_obj_set_style_text_font(object, ui_display_font(24), LV_PART_ITEMS);
    lv_obj_set_style_border_color(object, lv_color_hex(theme->border), LV_PART_ITEMS);
    lv_obj_set_style_border_width(object, 1, LV_PART_ITEMS);
    lv_obj_set_style_radius(object, 8, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(object, lv_color_hex(theme->accent),
                              LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(object, LV_OPA_COVER, LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(object, lv_color_hex(theme->on_accent),
                                LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(object, lv_color_hex(theme->accent),
                              LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(object, lv_color_hex(theme->on_accent),
                                LV_PART_ITEMS | LV_STATE_CHECKED);

    lv_keyboard_set_map(object, LV_KEYBOARD_MODE_TEXT_LOWER, keyboard_map_lower,
                        keyboard_ctrl_text);
    lv_keyboard_set_map(object, LV_KEYBOARD_MODE_TEXT_UPPER, keyboard_map_upper,
                        keyboard_ctrl_text);
    lv_keyboard_set_map(object, LV_KEYBOARD_MODE_SPECIAL, keyboard_map_special,
                        keyboard_ctrl_special);
}

static bool object_has_event_cb(lv_obj_t *object, lv_event_cb_t callback)
{
    uint32_t count = lv_obj_get_event_count(object);
    for (uint32_t i = 0; i < count; ++i) {
        lv_event_dsc_t *descriptor = lv_obj_get_event_dsc(object, i);
        if (descriptor != NULL && lv_event_dsc_get_cb(descriptor) == callback) {
            return true;
        }
    }
    return false;
}

static void keyboard_textarea_clicked(lv_event_t *event)
{
    lv_obj_t *textarea = (lv_obj_t *)lv_event_get_current_target(event);
    if (textarea == NULL || !lv_obj_is_click_focusable(textarea)) {
        return;
    }
    s_active_textarea = textarea;
}

static void keyboard_textarea_deleted(lv_event_t *event)
{
    lv_obj_t *textarea = (lv_obj_t *)lv_event_get_current_target(event);
    if (s_active_textarea == textarea) {
        s_active_textarea = NULL;
    }
}

static void keyboard_track(lv_obj_t *keyboard)
{
    for (int i = 0; i < UI_KEYBOARD_TRACK_MAX; ++i) {
        if (s_keyboards[i] == keyboard) {
            return;
        }
    }
    for (int i = 0; i < UI_KEYBOARD_TRACK_MAX; ++i) {
        if (s_keyboards[i] == NULL) {
            s_keyboards[i] = keyboard;
            return;
        }
    }
    ESP_LOGW(TAG, "Too many on-screen keyboards to track");
}

static void keyboard_untrack(lv_obj_t *keyboard)
{
    for (int i = 0; i < UI_KEYBOARD_TRACK_MAX; ++i) {
        if (s_keyboards[i] == keyboard) {
            s_keyboards[i] = NULL;
        }
    }
    if (s_active_keyboard == keyboard) {
        s_active_keyboard = NULL;
    }
}

static void keyboard_object_deleted(lv_event_t *event)
{
    lv_obj_t *keyboard = (lv_obj_t *)lv_event_get_current_target(event);
    keyboard_untrack(keyboard);
}

void ui_keyboard_bind(lv_obj_t *keyboard, lv_obj_t *textarea)
{
    if (keyboard == NULL) {
        return;
    }
    if (!object_has_event_cb(keyboard, keyboard_object_deleted)) {
        lv_obj_add_event_cb(keyboard, keyboard_object_deleted, LV_EVENT_DELETE, NULL);
    }
    keyboard_track(keyboard);
    s_active_keyboard = keyboard;
    if (textarea != NULL) {
        s_active_textarea = textarea;
    }
    if (keyboard_service_connected()) {
        lv_obj_set_hidden(keyboard, true);
    }
}

void ui_keyboard_hide(lv_obj_t *keyboard)
{
    if (keyboard == NULL) {
        return;
    }
    lv_obj_set_hidden(keyboard, true);
}

void ui_keyboard_show(lv_obj_t *keyboard, lv_obj_t *textarea)
{
    if (keyboard == NULL) {
        return;
    }
    lv_obj_set_hidden(keyboard, false);
    if (textarea != NULL) {
        lv_obj_add_state(textarea, LV_STATE_FOCUSED);
        lv_keyboard_set_textarea(keyboard, textarea);
    }
    ui_keyboard_bind(keyboard, textarea);
    if (keyboard_service_connected()) {
        lv_obj_set_hidden(keyboard, true);
        return;
    }
    lv_obj_move_foreground(keyboard);
    lv_obj_invalidate(keyboard);
}

static bool physical_key_is(const char *text, const char *name)
{
    return text != NULL && strcasecmp(text, name) == 0;
}

static void physical_key_apply(const keyboard_event_t *event)
{
    lv_obj_t *textarea = s_active_textarea;
    if (textarea == NULL || event == NULL) {
        return;
    }
    if (event->modifier & (KEYBOARD_MODIFIER_CTRL | KEYBOARD_MODIFIER_ALT)) {
        return;
    }

    if (physical_key_is(event->text, "backspace")) {
        lv_textarea_delete_char(textarea);
        return;
    }
    if (physical_key_is(event->text, "del")) {
        lv_textarea_delete_char_forward(textarea);
        return;
    }
    if (physical_key_is(event->text, "left")) {
        lv_textarea_cursor_left(textarea);
        return;
    }
    if (physical_key_is(event->text, "right")) {
        lv_textarea_cursor_right(textarea);
        return;
    }
    if (physical_key_is(event->text, "up")) {
        lv_textarea_cursor_up(textarea);
        return;
    }
    if (physical_key_is(event->text, "down")) {
        lv_textarea_cursor_down(textarea);
        return;
    }
    if (physical_key_is(event->text, "enter")) {
        if (lv_textarea_get_one_line(textarea)) {
            if (s_active_keyboard != NULL) {
                lv_obj_send_event(s_active_keyboard, LV_EVENT_READY, NULL);
            }
        } else {
            lv_textarea_add_char(textarea, '\n');
        }
        return;
    }
    if (physical_key_is(event->text, "esc")) {
        if (s_active_keyboard != NULL) {
            lv_obj_send_event(s_active_keyboard, LV_EVENT_CANCEL, NULL);
        }
        return;
    }
    if (physical_key_is(event->text, "tab")) {
        return;
    }
    if (event->text[0] != '\0' && event->text[1] == '\0') {
        lv_textarea_add_char(textarea, (uint32_t)(unsigned char)event->text[0]);
    }
}

static void physical_keyboard_timer(lv_timer_t *timer)
{
    (void)timer;

    bool connected = keyboard_service_connected();
    if (connected != s_physical_was_connected) {
        s_physical_was_connected = connected;
        if (connected) {
            for (int i = 0; i < UI_KEYBOARD_TRACK_MAX; ++i) {
                if (s_keyboards[i] != NULL) {
                    lv_obj_set_hidden(s_keyboards[i], true);
                }
            }
        } else if (s_active_keyboard != NULL && s_active_textarea != NULL) {
            lv_obj_add_state(s_active_textarea, LV_STATE_FOCUSED);
            lv_keyboard_set_textarea(s_active_keyboard, s_active_textarea);
            lv_obj_set_hidden(s_active_keyboard, false);
            lv_obj_move_foreground(s_active_keyboard);
            lv_obj_invalidate(s_active_keyboard);
        }
    }

    keyboard_event_t event;
    while (keyboard_service_take_event(&event)) {
        if (standby_physical_activity()) {
            continue;
        }
        physical_key_apply(&event);
    }
}

void ui_keyboard_input_init(void)
{
    if (s_physical_keyboard_timer != NULL) {
        return;
    }
    s_physical_was_connected = keyboard_service_connected();
    s_physical_keyboard_timer = lv_timer_create(physical_keyboard_timer, 10, NULL);
    if (s_physical_keyboard_timer == NULL) {
        ESP_LOGW(TAG, "Could not create the physical keyboard timer");
    }
}
