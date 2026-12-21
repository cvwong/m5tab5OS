#pragma once

#include <stdbool.h>
#include <stdint.h>

#define ALARM_COUNT 4

typedef struct {
    bool enabled;
    uint8_t hour;
    uint8_t minute;
} alarm_t;

void alarm_service_init(void);
alarm_t alarm_service_get(int index);
void alarm_service_set(int index, const alarm_t *alarm);

/** Called periodically from the LVGL task. */
void alarm_service_tick(void);
