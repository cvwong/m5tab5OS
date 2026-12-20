#pragma once

#include <stdint.h>

/**
 * @brief Read the saved backlight brightness.
 *
 * @param default_percent Value returned when no valid setting is stored.
 * @return Brightness in the range 5..100.
 */
uint8_t app_settings_get_brightness(uint8_t default_percent);

/**
 * @brief Persist the backlight brightness to NVS.
 */
void app_settings_set_brightness(uint8_t percent);
