#include "alarm_service.h"

#include <stdio.h>
#include <time.h>

#include "app_settings.h"
#include "audio_player.h"
#include "i18n.h"
#include "theme.h"
#include "ui_kit.h"

static alarm_t s_alarms[ALARM_COUNT];
static long s_last_minute_key = -1;
static lv_obj_t *s_ring_overlay;
static time_t s_ring_started;

static void make_key(int index, char *key, size_t size)
{
    snprintf(key, size, "alarm%d", index);
}

static void save_alarm(int index)
{
    uint32_t packed = ((uint32_t)s_alarms[index].hour << 8) |
                      (uint32_t)s_alarms[index].minute |
                      (s_alarms[index].enabled ? (1u << 16) : 0u);
    char key[12];
    make_key(index, key, sizeof(key));
    app_settings_set_u32(key, packed);
}

static void load_alarm(int index)
{
    static const uint8_t default_hours[ALARM_COUNT] = {7, 8, 12, 18};
    char key[12];
    make_key(index, key, sizeof(key));
    uint32_t fallback = (uint32_t)default_hours[index] << 8;
    uint32_t packed = app_settings_get_u32_or(key, fallback);
    s_alarms[index].hour = (uint8_t)((packed >> 8) & 0x1f);
    s_alarms[index].minute = (uint8_t)(packed & 0x3f);
    s_alarms[index].enabled = (packed & (1u << 16)) != 0;
    if (s_alarms[index].hour > 23) {
        s_alarms[index].hour = 0;
    }
    if (s_alarms[index].minute > 59) {
        s_alarms[index].minute = 0;
    }
}

void alarm_service_init(void)
{
    for (int i = 0; i < ALARM_COUNT; ++i) {
        load_alarm(i);
    }
}

alarm_t alarm_service_get(int index)
{
    alarm_t empty = {0};
    if (index < 0 || index >= ALARM_COUNT) {
        return empty;
    }
    return s_alarms[index];
}

void alarm_service_set(int index, const alarm_t *alarm)
{
    if (index < 0 || index >= ALARM_COUNT || alarm == NULL) {
        return;
    }
    s_alarms[index] = *alarm;
    if (s_alarms[index].hour > 23) {
        s_alarms[index].hour = 23;
    }
    if (s_alarms[index].minute > 59) {
        s_alarms[index].minute = 59;
    }
    save_alarm(index);
}

static void dismiss_ringing(void)
{
    audio_player_stop();
    s_ring_started = 0;
    if (s_ring_overlay != NULL) {
        lv_obj_delete(s_ring_overlay);
        s_ring_overlay = NULL;
    }
}

static void stop_ringing(lv_event_t *event)
{
    (void)event;
    dismiss_ringing();
}

static void show_ringing(const alarm_t *alarm)
{
    if (s_ring_overlay != NULL) {
        return;
    }

    const theme_palette_t *theme = theme_palette();
    s_ring_started = time(NULL);
    audio_player_play_tone(880, 0, true);
    s_ring_overlay = ui_overlay_create(lv_layer_top());
    lv_obj_t *panel = ui_modal_panel(s_ring_overlay, 460, 300);

    lv_obj_t *icon = ui_icon(panel, LV_SYMBOL_BELL, 48, theme->warning);
    lv_obj_set_pos(icon, 28, 24);

    lv_obj_t *title = ui_label_i18n(panel, STR_ALARM_RINGING, 28, theme->text);
    lv_obj_set_pos(title, 100, 32);

    char time_text[8];
    snprintf(time_text, sizeof(time_text), "%02u:%02u", alarm->hour, alarm->minute);
    lv_obj_t *time_label = ui_label(panel, time_text, 48, theme->text);
    lv_obj_set_style_text_font(time_label, ui_display_font(48), LV_PART_MAIN);
    lv_obj_align(time_label, LV_ALIGN_CENTER, 0, 14);

    lv_obj_t *stop = ui_button_i18n(panel, STR_STOP, 180, 56, UI_BUTTON_PRIMARY,
                                    stop_ringing, NULL);
    lv_obj_align(stop, LV_ALIGN_BOTTOM_MID, 0, -24);
}

void alarm_service_tick(void)
{
    time_t now = time(NULL);
    if (now < 1700000000) {
        return;
    }

    struct tm local;
    localtime_r(&now, &local);
    long minute_key = ((long)(local.tm_year + 1900) * 1000L + local.tm_yday) * 24L * 60L +
                      local.tm_hour * 60L + local.tm_min;
    if (s_ring_overlay != NULL && s_ring_started != 0 &&
        now - s_ring_started >= 300) {
        dismiss_ringing();
        return;
    }
    if (minute_key == s_last_minute_key) {
        return;
    }
    s_last_minute_key = minute_key;

    for (int i = 0; i < ALARM_COUNT; ++i) {
        if (s_alarms[i].enabled && s_alarms[i].hour == local.tm_hour &&
            s_alarms[i].minute == local.tm_min) {
            show_ringing(&s_alarms[i]);
            break;
        }
    }
}
