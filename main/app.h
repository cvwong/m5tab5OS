#pragma once

#include <stdbool.h>

#include "i18n.h"
#include "lvgl.h"

typedef struct app_descriptor {
    const char *id;
    i18n_str_t title;
    const char *icon;
    uint32_t color;
    bool show_in_home;
    bool default_shortcut;
    lv_obj_t *(*create)(lv_obj_t *parent);
    void (*tick)(void);
    void (*close)(void);
} app_descriptor_t;

#define APP_ID_HOME "home"
#define APP_ID_FILES "files"
#define APP_ID_EDITOR "editor"
#define APP_ID_DRAW "draw"
#define APP_ID_MEDIA "media"
#define APP_ID_REMOTE "remote"
#define APP_ID_PRINT "print"
#define APP_ID_SHARE "share"
#define APP_ID_CALC "calc"
#define APP_ID_ALARM "alarm"
#define APP_ID_SETTINGS "settings"
#define APP_ID_CAMERA "camera"
#define APP_ID_CALENDAR "calendar"
#define APP_ID_NOTES "notes"
