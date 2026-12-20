#pragma once

#include <stdint.h>

/**
 * @brief Build the Tab5 dashboard.
 *
 * Must be called from the LVGL task with the display lock held, after the
 * display has been started and rotated to landscape.
 *
 * @param initial_brightness Backlight percentage shown by the slider.
 */
void ui_init(uint8_t initial_brightness);
