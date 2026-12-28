#include "i18n.h"

#include "app_settings.h"

#define SETTING_LANGUAGE "lang"

static const char *const s_strings[UI_LANG_COUNT][STR_COUNT] = {
    [UI_LANG_EN] = {
#define I18N(id, en, zh) en,
#include "i18n_strings.def"
#undef I18N
    },
    [UI_LANG_ZH] = {
#define I18N(id, en, zh) zh,
#include "i18n_strings.def"
#undef I18N
    },
};

static ui_language_t s_language = UI_LANG_EN;

void i18n_init(void)
{
    uint8_t stored = UI_LANG_EN;
    if (app_settings_get_u8(SETTING_LANGUAGE, &stored) && stored < UI_LANG_COUNT) {
        s_language = (ui_language_t)stored;
    }
}

void i18n_set_language(ui_language_t language)
{
    if (language >= UI_LANG_COUNT) {
        return;
    }
    s_language = language;
    app_settings_set_u8(SETTING_LANGUAGE, (uint8_t)language);
}

ui_language_t i18n_language(void)
{
    return s_language;
}

const char *i18n(i18n_str_t id)
{
    if (id >= STR_COUNT) {
        return "";
    }
    return s_strings[s_language][id];
}

static int ui_scaled_font_size(int size)
{
    switch (size) {
    case 14:
        return 16;
    case 16:
        return 18;
    case 18:
        return 20;
    case 20:
        return 24;
    case 28:
        return 32;
    case 32:
        return 36;
    case 48:
        return 48;
    default:
        if (size <= 14) {
            return 16;
        }
        if (size <= 16) {
            return 18;
        }
        if (size <= 18) {
            return 20;
        }
        if (size <= 20) {
            return 24;
        }
        if (size <= 28) {
            return 32;
        }
        if (size <= 32) {
            return 36;
        }
        return 48;
    }
}

static const lv_font_t *ui_latin_font(int size)
{
    switch (size) {
    case 48:
        return &lv_font_montserrat_48;
    case 36:
        return &lv_font_montserrat_36;
    case 32:
        return &lv_font_montserrat_32;
    case 24:
        return &lv_font_montserrat_24;
    case 20:
        return &lv_font_montserrat_20;
    case 18:
        return &lv_font_montserrat_18;
    case 16:
        return &lv_font_montserrat_16;
    case 14:
    default:
        return &lv_font_montserrat_14;
    }
}

const lv_font_t *ui_font(int size)
{
    if (s_language == UI_LANG_ZH) {
        return &lv_font_source_han_sans_sc_16_cjk;
    }
    return ui_latin_font(ui_scaled_font_size(size));
}

const lv_font_t *ui_display_font(int size)
{
    return ui_latin_font(ui_scaled_font_size(size));
}

const lv_font_t *ui_symbol_font(int size)
{
    switch (size) {
    case 48:
        return &lv_font_montserrat_48;
    case 32:
        return &lv_font_montserrat_32;
    case 28:
        return &lv_font_montserrat_28;
    case 20:
        return &lv_font_montserrat_20;
    case 18:
        return &lv_font_montserrat_18;
    case 16:
        return &lv_font_montserrat_16;
    case 14:
    default:
        return &lv_font_montserrat_14;
    }
}
