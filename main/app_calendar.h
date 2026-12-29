#pragma once

#include "lvgl.h"

lv_obj_t *app_calendar_create(lv_obj_t *parent);
void app_calendar_tick(void);
void app_calendar_close(void);
