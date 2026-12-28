#pragma once

#include <stdint.h>

#include "lvgl.h"

typedef enum {
    UI_LANG_EN = 0,
    UI_LANG_ZH,
    UI_LANG_COUNT
} ui_language_t;

typedef enum {
#define I18N(id, en, zh) id,
#include "i18n_strings.def"
#undef I18N
    STR_COUNT
} i18n_str_t;

void i18n_init(void);
void i18n_set_language(ui_language_t language);
ui_language_t i18n_language(void);
const char *i18n(i18n_str_t id);

/**
 * @brief Font for the current language, with the requested visual size.
 *
 * Chinese text uses the built-in Source Han Sans CJK bitmap font, which is
 * available at 16 pixels.
 */
const lv_font_t *ui_font(int size);

/** Font for numeric and clock displays; always Latin, scaled like ui_font(). */
const lv_font_t *ui_display_font(int size);

/** Font used for LVGL symbol glyphs, independent of the UI language. */
const lv_font_t *ui_symbol_font(int size);
