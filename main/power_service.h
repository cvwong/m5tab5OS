#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool available;
    bool charging;
    uint16_t voltage_mv;
    int16_t current_ma;
    uint8_t percent;
} power_service_status_t;

void power_service_init(void);
void power_service_tick(void);
void power_service_get_status(power_service_status_t *status);
