#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Small helpers for the application's NVS namespace.
 */
bool app_settings_get_u8(const char *key, uint8_t *value);
uint8_t app_settings_get_u8_or(const char *key, uint8_t fallback);
void app_settings_set_u8(const char *key, uint8_t value);

bool app_settings_get_u32(const char *key, uint32_t *value);
uint32_t app_settings_get_u32_or(const char *key, uint32_t fallback);
void app_settings_set_u32(const char *key, uint32_t value);

bool app_settings_get_string(const char *key, char *value, size_t size);
void app_settings_set_string(const char *key, const char *value);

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

/**
 * @brief Read the saved standby timeout.
 *
 * @param default_seconds Value returned when no valid setting is stored.
 * @return Timeout in seconds (one of 0, 5, 10, 30, 60; 0 disables standby).
 */
uint8_t app_settings_get_standby_timeout(uint8_t default_seconds);

/**
 * @brief Persist the standby timeout to NVS.
 */
void app_settings_set_standby_timeout(uint8_t seconds);
