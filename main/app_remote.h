#pragma once

#include "lvgl.h"

lv_obj_t *app_remote_create(lv_obj_t *parent);
void app_remote_close(void);
void app_remote_tick(void);
