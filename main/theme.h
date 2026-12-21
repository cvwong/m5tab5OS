#pragma once

#include <stdint.h>

typedef enum {
    THEME_MODE_DARK = 0,
    THEME_MODE_LIGHT,
    THEME_MODE_COUNT
} theme_mode_t;

typedef enum {
    THEME_ACCENT_BLUE = 0,
    THEME_ACCENT_GREEN,
    THEME_ACCENT_PURPLE,
    THEME_ACCENT_ORANGE,
    THEME_ACCENT_COUNT
} theme_accent_t;

typedef struct {
    uint32_t bg;
    uint32_t bar;
    uint32_t sidebar;
    uint32_t panel;
    uint32_t panel_alt;
    uint32_t border;
    uint32_t text;
    uint32_t muted;
    uint32_t accent;
    uint32_t on_accent;
    uint32_t danger;
    uint32_t success;
    uint32_t warning;
    uint32_t scrim;
} theme_palette_t;

void theme_init(void);

const theme_palette_t *theme_palette(void);
theme_mode_t theme_mode(void);
void theme_set_mode(theme_mode_t mode);
theme_accent_t theme_accent(void);
void theme_set_accent(theme_accent_t accent);

uint32_t theme_accent_color(theme_accent_t accent);
const char *theme_mode_name(theme_mode_t mode);
const char *theme_accent_name(theme_accent_t accent);
