#pragma once

#include <stdbool.h>

#include "lvgl.h"

/**
 * @brief Apply the saved landscape orientation to the display and camera.
 *
 * Call after the LVGL display is created and before the UI is built.
 */
void orientation_init(lv_display_t *display);

/**
 * @brief Flip the landscape interface and camera image by 180 degrees.
 *
 * The choice is saved to NVS. This only swaps between the two portrait-panel
 * landscape rotations; the UI remains 1280x720.
 */
void orientation_set_flipped(bool flipped);

/** Return whether the interface is currently flipped by 180 degrees. */
bool orientation_is_flipped(void);
