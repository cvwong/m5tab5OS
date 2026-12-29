#pragma once

#include <stdint.h>

/**
 * @brief Start idle screen blanking. Call from the LVGL task.
 */
void standby_init(void);

/**
 * @brief Change the idle timeout at runtime.
 *
 * @param seconds Timeout in seconds (one of 0, 5, 10, 30, 60; 0 disables standby).
 */
void standby_set_timeout_seconds(uint16_t seconds);

/** Current idle timeout in seconds. */
uint16_t standby_get_timeout_seconds(void);
