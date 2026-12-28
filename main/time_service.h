#pragma once

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief Apply the saved UTC offset (or CONFIG_APP_TIMEZONE) to TZ.
 */
void time_service_init_timezone(void);

/**
 * @brief Initialize the RX8130 RTC and restore the system clock if it looks valid.
 */
void time_service_init(void);

/**
 * @brief Periodically persist the system clock to the RTC and after NTP syncs.
 */
void time_service_tick(void);

/**
 * @brief Set the system clock and RTC from local calendar fields.
 */
bool time_service_set_local(int year, int month, int day, int hour, int minute);

/** Current UTC offset in minutes (east positive, e.g. +480 for UTC+08:00). */
int time_service_utc_offset_minutes(void);

bool time_service_set_utc_offset_minutes(int minutes);

const char *time_service_ntp_server(void);

/** True when the system clock has been set to a plausible date. */
bool time_service_time_valid(void);
