#include "theme.h"

#include "app_settings.h"

#define SETTING_THEME "theme"
#define SETTING_ACCENT "accent"

static const uint32_t s_accent_colors[THEME_ACCENT_COUNT] = {
    [THEME_ACCENT_BLUE] = 0x2f8cff,
    [THEME_ACCENT_GREEN] = 0x22b573,
    [THEME_ACCENT_PURPLE] = 0x8b6cff,
    [THEME_ACCENT_ORANGE] = 0xf28c38,
};

static const char *const s_mode_names[THEME_MODE_COUNT] = {
    [THEME_MODE_DARK] = "Dark",
    [THEME_MODE_LIGHT] = "Light",
};

static const char *const s_accent_names[THEME_ACCENT_COUNT] = {
    [THEME_ACCENT_BLUE] = "Blue",
    [THEME_ACCENT_GREEN] = "Green",
    [THEME_ACCENT_PURPLE] = "Purple",
    [THEME_ACCENT_ORANGE] = "Orange",
};

static theme_mode_t s_mode = THEME_MODE_DARK;
static theme_accent_t s_accent = THEME_ACCENT_BLUE;
static theme_palette_t s_palette;

static void refresh_palette(void)
{
    uint32_t accent = s_accent_colors[s_accent];

    if (s_mode == THEME_MODE_DARK) {
        s_palette = (theme_palette_t){
            .bg = 0x0b0f14,
            .bar = 0x10151c,
            .sidebar = 0x0f141b,
            .panel = 0x151b23,
            .panel_alt = 0x1c2530,
            .border = 0x293442,
            .text = 0xf2f5f8,
            .muted = 0x8b97a8,
            .accent = accent,
            .on_accent = 0xffffff,
            .danger = 0xff5a5f,
            .success = 0x2ecc71,
            .warning = 0xf5a623,
            .scrim = 0x000000,
        };
    } else {
        s_palette = (theme_palette_t){
            .bg = 0xeef2f7,
            .bar = 0xf8fafc,
            .sidebar = 0xe7edf5,
            .panel = 0xffffff,
            .panel_alt = 0xf1f5fa,
            .border = 0xd4dce8,
            .text = 0x152131,
            .muted = 0x5f6b7c,
            .accent = accent,
            .on_accent = 0xffffff,
            .danger = 0xd9444c,
            .success = 0x1f9d61,
            .warning = 0xc47712,
            .scrim = 0x000000,
        };
    }
}

void theme_init(void)
{
    uint8_t mode = THEME_MODE_DARK;
    uint8_t accent = THEME_ACCENT_BLUE;

    if (app_settings_get_u8(SETTING_THEME, &mode) && mode < THEME_MODE_COUNT) {
        s_mode = (theme_mode_t)mode;
    }
    if (app_settings_get_u8(SETTING_ACCENT, &accent) && accent < THEME_ACCENT_COUNT) {
        s_accent = (theme_accent_t)accent;
    }
    refresh_palette();
}

const theme_palette_t *theme_palette(void)
{
    return &s_palette;
}

theme_mode_t theme_mode(void)
{
    return s_mode;
}

void theme_set_mode(theme_mode_t mode)
{
    if (mode >= THEME_MODE_COUNT || mode == s_mode) {
        return;
    }
    s_mode = mode;
    app_settings_set_u8(SETTING_THEME, (uint8_t)mode);
    refresh_palette();
}

theme_accent_t theme_accent(void)
{
    return s_accent;
}

void theme_set_accent(theme_accent_t accent)
{
    if (accent >= THEME_ACCENT_COUNT || accent == s_accent) {
        return;
    }
    s_accent = accent;
    app_settings_set_u8(SETTING_ACCENT, (uint8_t)accent);
    refresh_palette();
}

uint32_t theme_accent_color(theme_accent_t accent)
{
    return accent < THEME_ACCENT_COUNT ? s_accent_colors[accent] : s_accent_colors[THEME_ACCENT_BLUE];
}

const char *theme_mode_name(theme_mode_t mode)
{
    return mode < THEME_MODE_COUNT ? s_mode_names[mode] : "";
}

const char *theme_accent_name(theme_accent_t accent)
{
    return accent < THEME_ACCENT_COUNT ? s_accent_names[accent] : "";
}
