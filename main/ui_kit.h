#pragma once

#include <stdbool.h>

#include "i18n.h"
#include "lvgl.h"

typedef enum {
    UI_BUTTON_PRIMARY = 0,
    UI_BUTTON_SECONDARY,
    UI_BUTTON_GHOST,
    UI_BUTTON_DANGER,
} ui_button_style_t;

/** Style a screen or container with the current theme background. */
void ui_apply_screen(lv_obj_t *obj);

lv_obj_t *ui_label(lv_obj_t *parent, const char *text, int font_size, uint32_t color);
lv_obj_t *ui_label_i18n(lv_obj_t *parent, i18n_str_t text, int font_size, uint32_t color);
lv_obj_t *ui_icon(lv_obj_t *parent, const char *symbol, int font_size, uint32_t color);

void ui_label_set_text(lv_obj_t *label, const char *text);
void ui_label_set_i18n(lv_obj_t *label, i18n_str_t text);

lv_obj_t *ui_button(lv_obj_t *parent, const char *text, lv_coord_t width, lv_coord_t height,
                    ui_button_style_t style, lv_event_cb_t callback, void *user_data);
lv_obj_t *ui_button_i18n(lv_obj_t *parent, i18n_str_t text, lv_coord_t width,
                         lv_coord_t height, ui_button_style_t style, lv_event_cb_t callback,
                         void *user_data);
lv_obj_t *ui_button_icon(lv_obj_t *parent, const char *symbol, lv_coord_t width,
                         lv_coord_t height, ui_button_style_t style, lv_event_cb_t callback,
                         void *user_data);

lv_obj_t *ui_button_label(lv_obj_t *button);
void ui_button_set_text(lv_obj_t *button, const char *text);
void ui_button_set_text_i18n(lv_obj_t *button, i18n_str_t text);
void ui_button_set_enabled(lv_obj_t *button, bool enabled);
/** Change a button between primary/secondary/etc. styling. */
void ui_button_set_style(lv_obj_t *button, ui_button_style_t style);

lv_obj_t *ui_card(lv_obj_t *parent);
lv_obj_t *ui_panel(lv_obj_t *parent, uint32_t color);

/** Create a dimmed full-screen overlay. Returns the overlay object. */
lv_obj_t *ui_overlay_create(lv_obj_t *parent);
/** Create a centered card inside an overlay; returns the card. */
lv_obj_t *ui_modal_panel(lv_obj_t *overlay, int width, int height);

void ui_style_switch(lv_obj_t *object);
void ui_style_slider(lv_obj_t *object);
void ui_style_textarea(lv_obj_t *object);
void ui_style_keyboard(lv_obj_t *object);

/** Hide the on-screen keyboard without closing its dialog. */
void ui_keyboard_hide(lv_obj_t *keyboard);
/** Show the on-screen keyboard and focus it on a textarea. */
void ui_keyboard_show(lv_obj_t *keyboard, lv_obj_t *textarea);

/** Bind a keyboard to the textarea that should receive physical key events. */
void ui_keyboard_bind(lv_obj_t *keyboard, lv_obj_t *textarea);

/**
 * @brief Create the timer that applies queued physical-keyboard events.
 *
 * Call with the display lock held.  The physical keyboard itself is polled by
 * keyboard_service.c, so it can be connected after boot.
 */
void ui_keyboard_input_init(void);
