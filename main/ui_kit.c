#include "ui_kit.h"

#include <string.h>

#include "theme.h"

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
}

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
    lv_obj_set_style_text_font(object, ui_font(16), LV_PART_ITEMS);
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
}
