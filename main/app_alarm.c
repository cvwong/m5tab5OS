#include "app_alarm.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "alarm_service.h"
#include "audio_player.h"
#include "theme.h"
#include "ui_kit.h"

static lv_obj_t *s_time_labels[ALARM_COUNT];

static void test_sound_clicked(lv_event_t *event)
{
    (void)event;
    audio_player_play_tone(880, 2000, false);
}

static void refresh_row(int index)
{
    alarm_t alarm = alarm_service_get(index);
    char text[8];
    snprintf(text, sizeof(text), "%02u:%02u", alarm.hour, alarm.minute);
    if (s_time_labels[index] != NULL) {
        ui_label_set_text(s_time_labels[index], text);
    }
}

static void adjust_alarm(lv_event_t *event)
{
    intptr_t code = (intptr_t)lv_event_get_user_data(event);
    int index = (int)(code / 4);
    int operation = (int)(code % 4);
    if (index < 0 || index >= ALARM_COUNT) {
        return;
    }

    alarm_t alarm = alarm_service_get(index);
    if (operation == 0) {
        alarm.hour = (uint8_t)((alarm.hour + 23) % 24);
    } else if (operation == 1) {
        alarm.hour = (uint8_t)((alarm.hour + 1) % 24);
    } else if (operation == 2) {
        alarm.minute = (uint8_t)((alarm.minute + 59) % 60);
    } else {
        alarm.minute = (uint8_t)((alarm.minute + 1) % 60);
    }
    alarm_service_set(index, &alarm);
    refresh_row(index);
}

static void toggle_alarm(lv_event_t *event)
{
    intptr_t index = (intptr_t)lv_event_get_user_data(event);
    if (index < 0 || index >= ALARM_COUNT) {
        return;
    }
    lv_obj_t *sw = (lv_obj_t *)lv_event_get_target(event);
    alarm_t alarm = alarm_service_get((int)index);
    alarm.enabled = lv_obj_has_state(sw, LV_STATE_CHECKED);
    alarm_service_set((int)index, &alarm);
}

static lv_obj_t *create_alarm_card(lv_obj_t *parent, int index)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *card = ui_card(parent);
    lv_obj_set_height(card, 108);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(card, 10, LV_PART_MAIN);

    char index_text[4];
    snprintf(index_text, sizeof(index_text), "%d", index + 1);
    lv_obj_t *index_label = ui_label(card, index_text, 20, theme->accent);
    lv_obj_set_style_min_width(index_label, 28, LV_PART_MAIN);

    s_time_labels[index] = ui_label(card, "00:00", 48, theme->text);
    lv_obj_set_style_text_font(s_time_labels[index], ui_display_font(48), LV_PART_MAIN);
    lv_obj_set_style_min_width(s_time_labels[index], 190, LV_PART_MAIN);

    static const char *const labels[] = {"H-", "H+", "M-", "M+"};
    for (int op = 0; op < 4; ++op) {
        ui_button(card, labels[op], 68, 48, UI_BUTTON_SECONDARY, adjust_alarm,
                  (void *)(intptr_t)(index * 4 + op));
    }

    lv_obj_t *spacer = lv_obj_create(card);
    lv_obj_remove_style_all(spacer);
    lv_obj_set_size(spacer, 1, 1);
    lv_obj_set_flex_grow(spacer, 1);

    lv_obj_t *sw = lv_switch_create(card);
    ui_style_switch(sw);
    lv_obj_set_size(sw, 58, 30);
    alarm_t alarm = alarm_service_get(index);
    if (alarm.enabled) {
        lv_obj_add_state(sw, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(sw, toggle_alarm, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)index);
    refresh_row(index);
    return card;
}

lv_obj_t *app_alarm_create(lv_obj_t *parent)
{
    const theme_palette_t *theme = theme_palette();
    memset(s_time_labels, 0, sizeof(s_time_labels));

    lv_obj_t *root = lv_obj_create(parent);
    lv_obj_remove_style_all(root);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(root, lv_color_hex(theme->bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_scrollable(root, true);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 22, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 12, LV_PART_MAIN);

    lv_obj_t *intro = lv_obj_create(root);
    lv_obj_remove_style_all(intro);
    lv_obj_set_width(intro, LV_PCT(100));
    lv_obj_set_height(intro, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(intro, false);
    lv_obj_set_flex_flow(intro, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(intro, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(intro, 10, LV_PART_MAIN);
    lv_obj_t *hint = ui_label_i18n(intro, STR_ALARM_HINT, 16, theme->muted);
    lv_obj_set_flex_grow(hint, 1);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_DOT);
    ui_button_i18n(intro, STR_ALARM_TEST, 150, 40, UI_BUTTON_SECONDARY,
                   test_sound_clicked, NULL);

    for (int i = 0; i < ALARM_COUNT; ++i) {
        create_alarm_card(root, i);
    }
    return root;
}
