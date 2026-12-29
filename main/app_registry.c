#include "app_registry.h"

#include <string.h>

#include "app_alarm.h"
#include "app_calc.h"
#include "app_calendar.h"
#include "app_camera.h"
#include "app_draw.h"
#include "app_editor.h"
#include "app_files.h"
#include "app_home.h"
#include "app_media.h"
#include "app_notes.h"
#include "app_print.h"
#include "app_remote.h"
#include "app_settings_ui.h"
#include "app_share.h"

static const app_descriptor_t s_apps[] = {
    {
        .id = APP_ID_HOME,
        .title = STR_HOME,
        .icon = LV_SYMBOL_HOME,
        .color = 0x2f8cff,
        .show_in_home = false,
        .default_shortcut = false,
        .create = app_home_create,
    },
    {
        .id = APP_ID_FILES,
        .title = STR_APP_FILES,
        .icon = LV_SYMBOL_DIRECTORY,
        .color = 0x3b82f6,
        .show_in_home = true,
        .default_shortcut = true,
        .create = app_files_create,
        .tick = app_files_tick,
        .close = app_files_close,
    },
    {
        .id = APP_ID_EDITOR,
        .title = STR_APP_EDITOR,
        .icon = LV_SYMBOL_EDIT,
        .color = 0x8b5cf6,
        .show_in_home = true,
        .default_shortcut = true,
        .create = app_editor_create,
        .close = app_editor_close,
    },
    {
        .id = APP_ID_DRAW,
        .title = STR_APP_DRAW,
        .icon = LV_SYMBOL_IMAGE,
        .color = 0xf97316,
        .show_in_home = true,
        .default_shortcut = true,
        .create = app_draw_create,
        .close = app_draw_close,
    },
    {
        .id = APP_ID_MEDIA,
        .title = STR_APP_MEDIA,
        .icon = LV_SYMBOL_AUDIO,
        .color = 0x14b8a6,
        .show_in_home = true,
        .default_shortcut = true,
        .create = app_media_create,
        .tick = app_media_tick,
        .close = app_media_close,
    },
    {
        .id = APP_ID_REMOTE,
        .title = STR_APP_REMOTE,
        .icon = LV_SYMBOL_KEYBOARD,
        .color = 0x6366f1,
        .show_in_home = true,
        .default_shortcut = true,
        .create = app_remote_create,
        .tick = app_remote_tick,
        .close = app_remote_close,
    },
    {
        .id = APP_ID_PRINT,
        .title = STR_APP_PRINT,
        .icon = LV_SYMBOL_FILE,
        .color = 0x64748b,
        .show_in_home = true,
        .default_shortcut = true,
        .create = app_print_create,
        .tick = app_print_tick,
        .close = app_print_close,
    },
    {
        .id = APP_ID_SHARE,
        .title = STR_APP_SHARE,
        .icon = LV_SYMBOL_UPLOAD,
        .color = 0x22c55e,
        .show_in_home = true,
        .default_shortcut = true,
        .create = app_share_create,
        .tick = app_share_tick,
    },
    {
        .id = APP_ID_CALC,
        .title = STR_APP_CALC,
        .icon = LV_SYMBOL_PLUS,
        .color = 0x0ea5e9,
        .show_in_home = true,
        .default_shortcut = true,
        .create = app_calc_create,
    },
    {
        .id = APP_ID_ALARM,
        .title = STR_APP_ALARM,
        .icon = LV_SYMBOL_BELL,
        .color = 0xf59e0b,
        .show_in_home = true,
        .default_shortcut = true,
        .create = app_alarm_create,
    },
    {
        .id = APP_ID_SETTINGS,
        .title = STR_APP_SETTINGS,
        .icon = LV_SYMBOL_SETTINGS,
        .color = 0x6b7280,
        .show_in_home = true,
        .default_shortcut = true,
        .create = app_settings_ui_create,
        .tick = app_settings_ui_tick,
    },
    {
        .id = APP_ID_CAMERA,
        .title = STR_APP_CAMERA,
        .icon = LV_SYMBOL_VIDEO,
        .color = 0xec4899,
        .show_in_home = true,
        .default_shortcut = true,
        .create = app_camera_create,
        .close = app_camera_close,
    },
    {
        .id = APP_ID_CALENDAR,
        .title = STR_APP_CALENDAR,
        .icon = LV_SYMBOL_LIST,
        .color = 0x0ea5e9,
        .show_in_home = true,
        .default_shortcut = true,
        .create = app_calendar_create,
        .tick = app_calendar_tick,
        .close = app_calendar_close,
    },
    {
        .id = APP_ID_NOTES,
        .title = STR_APP_NOTES,
        .icon = LV_SYMBOL_FILE,
        .color = 0xeab308,
        .show_in_home = true,
        .default_shortcut = true,
        .create = app_notes_create,
        .close = app_notes_close,
    },
};

const app_descriptor_t *app_registry_all(size_t *count)
{
    if (count != NULL) {
        *count = sizeof(s_apps) / sizeof(s_apps[0]);
    }
    return s_apps;
}

const app_descriptor_t *app_registry_find(const char *id)
{
    if (id == NULL) {
        return NULL;
    }
    size_t count = 0;
    const app_descriptor_t *apps = app_registry_all(&count);
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(apps[i].id, id) == 0) {
            return &apps[i];
        }
    }
    return NULL;
}

const app_descriptor_t *app_registry_home(void)
{
    return app_registry_find(APP_ID_HOME);
}

uint32_t app_registry_default_shortcuts(void)
{
    size_t count = 0;
    const app_descriptor_t *apps = app_registry_all(&count);
    uint32_t mask = 0;
    for (size_t i = 0; i < count && i < 32; ++i) {
        if (apps[i].default_shortcut) {
            mask |= 1u << i;
        }
    }
    return mask;
}
