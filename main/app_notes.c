#include "app_notes.h"

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "i18n.h"
#include "notes_storage.h"
#include "theme.h"
#include "ui_kit.h"

#define TAG "app_notes"
#define NOTE_INK 0x1a1d24

static const uint32_t s_note_colors[NOTES_COLOR_COUNT] = {
    0xf2d77a, 0xf4a9b8, 0x9fcdf5, 0x8fe3cf, 0xc8b6f5, 0xf5bf8e,
};
static const char *const s_months_short_en[] = {
    "JAN", "FEB", "MAR", "APR", "MAY", "JUN",
    "JUL", "AUG", "SEP", "OCT", "NOV", "DEC",
};

static sticky_note_t s_notes[NOTES_MAX];
static size_t s_note_count;
static bool s_chinese;

static lv_obj_t *s_board;
static lv_obj_t *s_empty_state;
static lv_obj_t *s_count_label;
static lv_obj_t *s_add_button;
static lv_obj_t *s_note_slots[NOTES_MAX];
static lv_obj_t *s_note_texts[NOTES_MAX];
static lv_obj_t *s_note_dates[NOTES_MAX];

static lv_obj_t *s_editor_overlay;
static lv_obj_t *s_editor_paper;
static lv_obj_t *s_editor_textarea;
static lv_obj_t *s_editor_keyboard;
static lv_obj_t *s_swatches[NOTES_COLOR_COUNT];
static int s_editor_index = -1;
static bool s_editor_open;

static void note_editor_open(int index);

static bool text_has_content(const char *text)
{
    if (text == NULL) {
        return false;
    }
    for (const unsigned char *cursor = (const unsigned char *)text; *cursor != '\0'; ++cursor) {
        if (!isspace(*cursor)) {
            return true;
        }
    }
    return false;
}

static void note_copy_text(char *destination, size_t size, const char *source)
{
    if (destination == NULL || size == 0) {
        return;
    }
    snprintf(destination, size, "%s", source != NULL ? source : "");
}

static void note_format_date(char *buffer, size_t size, int64_t timestamp)
{
    if (timestamp <= 0) {
        snprintf(buffer, size, "--");
        return;
    }
    time_t time_value = (time_t)timestamp;
    struct tm local;
    if (localtime_r(&time_value, &local) == NULL) {
        snprintf(buffer, size, "--");
        return;
    }
    if (s_chinese) {
        snprintf(buffer, size, "%d月%d日", local.tm_mon + 1, local.tm_mday);
    } else {
        snprintf(buffer, size, "%s %d", s_months_short_en[local.tm_mon], local.tm_mday);
    }
}

static void notes_save(void)
{
    if (!notes_storage_save(s_notes, s_note_count)) {
        ESP_LOGW(TAG, "Could not save sticky notes");
    }
}

static void notes_draw_board(void)
{
    char count_text[24];
    snprintf(count_text, sizeof(count_text), "%u / %u", (unsigned)s_note_count,
             (unsigned)NOTES_MAX);
    ui_label_set_text(s_count_label, count_text);
    lv_obj_set_hidden(s_add_button, s_note_count >= NOTES_MAX);

    if (s_note_count == 0) {
        lv_obj_set_hidden(s_board, true);
        lv_obj_set_hidden(s_empty_state, false);
    } else {
        lv_obj_set_hidden(s_board, false);
        lv_obj_set_hidden(s_empty_state, true);
    }

    for (int i = 0; i < NOTES_MAX; ++i) {
        lv_obj_t *slot = s_note_slots[i];
        lv_obj_t *text = s_note_texts[i];
        lv_obj_t *date = s_note_dates[i];
        if (slot == NULL || text == NULL || date == NULL) {
            continue;
        }
        if (i < (int)s_note_count) {
            uint8_t color = s_notes[i].color % NOTES_COLOR_COUNT;
            lv_obj_set_clickable(slot, true);
            lv_obj_set_style_bg_color(slot, lv_color_hex(s_note_colors[color]), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(slot, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_hidden(text, false);
            lv_obj_set_hidden(date, false);
            if (text_has_content(s_notes[i].text)) {
                lv_label_set_text(text, s_notes[i].text);
                lv_obj_set_style_text_opa(text, LV_OPA_COVER, LV_PART_MAIN);
            } else {
                lv_label_set_text(text, i18n(STR_NOTES_EMPTY_NOTE));
                lv_obj_set_style_text_opa(text, LV_OPA_50, LV_PART_MAIN);
            }
            char date_text[32];
            note_format_date(date_text, sizeof(date_text), s_notes[i].timestamp);
            lv_label_set_text(date, date_text);
        } else {
            lv_obj_set_clickable(slot, false);
            lv_obj_set_style_bg_opa(slot, LV_OPA_TRANSP, LV_PART_MAIN);
            lv_obj_set_hidden(text, true);
            lv_obj_set_hidden(date, true);
        }
    }
}

static void note_editor_close(void);

static void note_editor_save_current(bool redraw)
{
    if (!s_editor_open || s_editor_index < 0 || s_editor_index >= (int)s_note_count ||
        s_editor_textarea == NULL) {
        return;
    }
    const char *text = lv_textarea_get_text(s_editor_textarea);
    if (!text_has_content(text)) {
        memmove(&s_notes[s_editor_index], &s_notes[s_editor_index + 1],
                (s_note_count - (size_t)s_editor_index - 1u) * sizeof(s_notes[0]));
        s_note_count--;
    } else {
        note_copy_text(s_notes[s_editor_index].text, sizeof(s_notes[s_editor_index].text), text);
        s_notes[s_editor_index].timestamp = (int64_t)time(NULL);
    }
    notes_save();
    if (redraw) {
        notes_draw_board();
    }
}

static lv_obj_t *paper_button_create(lv_obj_t *parent, i18n_str_t text, bool primary,
                                     lv_coord_t width, lv_event_cb_t callback)
{
    lv_obj_t *button = lv_button_create(parent);
    lv_obj_set_size(button, width, 46);
    lv_obj_set_style_radius(button, 12, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(button, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(button, primary ? 0 : 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(button, lv_color_hex(NOTE_INK), LV_PART_MAIN);
    lv_obj_set_style_border_opa(button, primary ? LV_OPA_TRANSP : LV_OPA_50, LV_PART_MAIN);
    lv_obj_set_style_bg_color(button, lv_color_hex(NOTE_INK), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(button, primary ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_pad_all(button, 0, LV_PART_MAIN);

    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, i18n(text));
    lv_obj_set_style_text_font(label, ui_font(16), LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(primary ? 0xffffff : NOTE_INK),
                                LV_PART_MAIN);
    lv_obj_center(label);
    if (callback != NULL) {
        lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, NULL);
    }
    return button;
}

static void note_editor_paint(void)
{
    if (!s_editor_open || s_editor_index < 0 || s_editor_index >= (int)s_note_count) {
        return;
    }
    uint8_t color = s_notes[s_editor_index].color % NOTES_COLOR_COUNT;
    lv_obj_set_style_bg_color(s_editor_paper, lv_color_hex(s_note_colors[color]), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_editor_paper, LV_OPA_COVER, LV_PART_MAIN);
    for (int i = 0; i < NOTES_COLOR_COUNT; ++i) {
        if (s_swatches[i] != NULL) {
            lv_obj_set_style_border_opa(s_swatches[i],
                                        i == (int)color ? LV_OPA_COVER : LV_OPA_30,
                                        LV_PART_MAIN);
        }
    }
}

static void swatch_clicked(lv_event_t *event)
{
    int color = (int)(intptr_t)lv_event_get_user_data(event);
    if (!s_editor_open || s_editor_index < 0 || s_editor_index >= (int)s_note_count) {
        return;
    }
    if (color < 0 || color >= NOTES_COLOR_COUNT) {
        return;
    }
    s_notes[s_editor_index].color = (uint8_t)color;
    note_editor_paint();
}

static void note_textarea_clicked(lv_event_t *event)
{
    (void)event;
    ui_keyboard_show(s_editor_keyboard, s_editor_textarea);
}

static void note_editor_delete_current(void)
{
    if (s_editor_index >= 0 && s_editor_index < (int)s_note_count) {
        memmove(&s_notes[s_editor_index], &s_notes[s_editor_index + 1],
                (s_note_count - (size_t)s_editor_index - 1u) * sizeof(s_notes[0]));
        s_note_count--;
    }
    notes_save();
    notes_draw_board();
    note_editor_close();
}

static void note_editor_save_and_close(void)
{
    note_editor_save_current(true);
    note_editor_close();
}

static void done_clicked(lv_event_t *event)
{
    (void)event;
    note_editor_save_and_close();
}

static void delete_clicked(lv_event_t *event)
{
    (void)event;
    note_editor_delete_current();
}

static void editor_keyboard_event(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_READY) {
        note_editor_save_and_close();
    } else if (code == LV_EVENT_CANCEL) {
        ui_keyboard_hide(s_editor_keyboard);
    }
}

static void note_editor_close(void)
{
    if (s_editor_overlay != NULL) {
        lv_obj_delete(s_editor_overlay);
    }
    s_editor_overlay = NULL;
    s_editor_paper = NULL;
    s_editor_textarea = NULL;
    s_editor_keyboard = NULL;
    s_editor_index = -1;
    s_editor_open = false;
    memset(s_swatches, 0, sizeof(s_swatches));
}

static void note_slot_clicked(lv_event_t *event)
{
    int index = (int)(intptr_t)lv_event_get_user_data(event);
    if (index < 0 || index >= (int)s_note_count) {
        return;
    }
    note_editor_open(index);
}

static void add_clicked(lv_event_t *event)
{
    (void)event;
    if (s_note_count >= NOTES_MAX) {
        return;
    }
    memmove(&s_notes[1], &s_notes[0], s_note_count * sizeof(s_notes[0]));
    s_note_count++;
    memset(&s_notes[0], 0, sizeof(s_notes[0]));
    s_notes[0].color = (uint8_t)((s_note_count - 1u) % NOTES_COLOR_COUNT);
    s_notes[0].timestamp = (int64_t)time(NULL);
    notes_draw_board();
    note_editor_open(0);
}

static lv_obj_t *swatch_create(lv_obj_t *parent, int index)
{
    lv_obj_t *swatch = lv_obj_create(parent);
    lv_obj_remove_style_all(swatch);
    lv_obj_set_scrollable(swatch, false);
    lv_obj_set_clickable(swatch, true);
    lv_obj_set_size(swatch, 38, 38);
    lv_obj_set_style_radius(swatch, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(swatch, lv_color_hex(s_note_colors[index]), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(swatch, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(swatch, lv_color_hex(NOTE_INK), LV_PART_MAIN);
    lv_obj_set_style_border_width(swatch, 3, LV_PART_MAIN);
    lv_obj_set_style_border_opa(swatch, LV_OPA_30, LV_PART_MAIN);
    lv_obj_add_event_cb(swatch, swatch_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)index);
    return swatch;
}

static void note_editor_open(int index)
{
    if (index < 0 || index >= (int)s_note_count) {
        return;
    }
    if (s_editor_overlay != NULL) {
        note_editor_save_current(false);
        note_editor_close();
    }
    s_editor_index = index;
    s_editor_open = true;

    s_editor_overlay = ui_overlay_create(lv_layer_top());
    lv_obj_t *paper = lv_obj_create(s_editor_overlay);
    s_editor_paper = paper;
    lv_obj_remove_style_all(paper);
    lv_obj_set_scrollable(paper, false);
    lv_obj_set_size(paper, 960, 360);
    lv_obj_align(paper, LV_ALIGN_TOP_MID, 0, 24);
    lv_obj_set_style_radius(paper, 24, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(paper, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(paper, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(paper, 20, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(paper, 28, LV_PART_MAIN);
    lv_obj_set_style_shadow_opa(paper, LV_OPA_40, LV_PART_MAIN);
    lv_obj_set_style_shadow_color(paper, lv_color_hex(0x000000), LV_PART_MAIN);
    lv_obj_set_style_shadow_offset_y(paper, 8, LV_PART_MAIN);
    lv_obj_set_flex_flow(paper, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(paper, 12, LV_PART_MAIN);

    lv_obj_t *textarea = lv_textarea_create(paper);
    s_editor_textarea = textarea;
    ui_style_textarea(textarea);
    lv_obj_set_width(textarea, LV_PCT(100));
    lv_obj_set_flex_grow(textarea, 1);
    lv_obj_set_style_bg_opa(textarea, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(textarea, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(textarea, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(textarea, 0, LV_PART_MAIN);
    lv_obj_set_style_text_color(textarea, lv_color_hex(NOTE_INK), LV_PART_MAIN);
    lv_obj_set_style_text_font(textarea, ui_font(24), LV_PART_MAIN);
    lv_obj_set_style_border_color(textarea, lv_color_hex(NOTE_INK),
                                  LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(textarea, 2, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_border_side(textarea, LV_BORDER_SIDE_LEFT,
                                 LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_pad_left(textarea, -1, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_style_anim_duration(textarea, 400, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_obj_set_scrollbar_mode(textarea, LV_SCROLLBAR_MODE_OFF);
    lv_textarea_set_max_length(textarea, NOTES_MAX_TEXT_CHARS);
    lv_textarea_set_text(textarea, s_notes[index].text);
    lv_textarea_set_cursor_pos(textarea, LV_TEXTAREA_CURSOR_LAST);
    lv_obj_add_event_cb(textarea, note_textarea_clicked, LV_EVENT_CLICKED, NULL);

    lv_obj_t *tools = lv_obj_create(paper);
    lv_obj_remove_style_all(tools);
    lv_obj_set_scrollable(tools, false);
    lv_obj_set_width(tools, LV_PCT(100));
    lv_obj_set_height(tools, 46);
    lv_obj_set_flex_flow(tools, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(tools, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(tools, 10, LV_PART_MAIN);
    for (int i = 0; i < NOTES_COLOR_COUNT; ++i) {
        s_swatches[i] = swatch_create(tools, i);
    }
    lv_obj_t *spacer = lv_obj_create(tools);
    lv_obj_remove_style_all(spacer);
    lv_obj_set_scrollable(spacer, false);
    lv_obj_set_height(spacer, 1);
    lv_obj_set_flex_grow(spacer, 1);
    paper_button_create(tools, STR_NOTES_DELETE, false, 110, delete_clicked);
    paper_button_create(tools, STR_NOTES_DONE, true, 100, done_clicked);

    s_editor_keyboard = lv_keyboard_create(s_editor_overlay);
    ui_style_keyboard(s_editor_keyboard);
    lv_obj_set_size(s_editor_keyboard, LV_PCT(100), 330);
    lv_obj_align(s_editor_keyboard, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_mode(s_editor_keyboard, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_obj_add_event_cb(s_editor_keyboard, editor_keyboard_event, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(s_editor_keyboard, editor_keyboard_event, LV_EVENT_CANCEL, NULL);

    note_editor_paint();
    ui_keyboard_show(s_editor_keyboard, textarea);
}

static void notes_build_ui(lv_obj_t *root)
{
    const theme_palette_t *theme = theme_palette();

    lv_obj_t *header = lv_obj_create(root);
    lv_obj_remove_style_all(header);
    lv_obj_set_scrollable(header, false);
    lv_obj_set_width(header, LV_PCT(100));
    lv_obj_set_height(header, 52);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(header, 12, LV_PART_MAIN);

    ui_label_i18n(header, STR_APP_NOTES, 28, theme->text);

    lv_obj_t *pill = lv_obj_create(header);
    lv_obj_remove_style_all(pill);
    lv_obj_set_scrollable(pill, false);
    lv_obj_set_size(pill, LV_SIZE_CONTENT, 32);
    lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(pill, lv_color_hex(theme->panel_alt), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(pill, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(pill, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(pill, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    s_count_label = ui_label(pill, "", 16, theme->muted);

    lv_obj_t *spacer = lv_obj_create(header);
    lv_obj_remove_style_all(spacer);
    lv_obj_set_scrollable(spacer, false);
    lv_obj_set_height(spacer, 1);
    lv_obj_set_flex_grow(spacer, 1);

    s_add_button = ui_button_i18n(header, STR_NOTES_NEW, 180, 46, UI_BUTTON_PRIMARY,
                                  add_clicked, NULL);

    s_board = lv_obj_create(root);
    lv_obj_remove_style_all(s_board);
    lv_obj_set_scrollable(s_board, false);
    lv_obj_set_width(s_board, LV_PCT(100));
    lv_obj_set_flex_grow(s_board, 1);
    lv_obj_set_flex_flow(s_board, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_board, 16, LV_PART_MAIN);

    for (int row = 0; row < 3; ++row) {
        lv_obj_t *row_obj = lv_obj_create(s_board);
        lv_obj_remove_style_all(row_obj);
        lv_obj_set_scrollable(row_obj, false);
        lv_obj_set_width(row_obj, LV_PCT(100));
        lv_obj_set_flex_grow(row_obj, 1);
        lv_obj_set_flex_flow(row_obj, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(row_obj, 16, LV_PART_MAIN);
        for (int col = 0; col < 4; ++col) {
            int index = row * 4 + col;
            lv_obj_t *slot = lv_obj_create(row_obj);
            lv_obj_remove_style_all(slot);
            lv_obj_set_scrollable(slot, false);
            lv_obj_set_clickable(slot, true);
            lv_obj_set_flex_grow(slot, 1);
            lv_obj_set_height(slot, LV_PCT(100));
            lv_obj_set_style_radius(slot, 20, LV_PART_MAIN);
            lv_obj_set_style_bg_opa(slot, LV_OPA_TRANSP, LV_PART_MAIN);
            lv_obj_set_style_pad_all(slot, 18, LV_PART_MAIN);
            lv_obj_set_flex_flow(slot, LV_FLEX_FLOW_COLUMN);
            lv_obj_set_style_pad_row(slot, 6, LV_PART_MAIN);
            lv_obj_add_event_cb(slot, note_slot_clicked, LV_EVENT_CLICKED,
                                (void *)(intptr_t)index);
            s_note_slots[index] = slot;

            lv_obj_t *text = lv_label_create(slot);
            lv_obj_set_width(text, LV_PCT(100));
            lv_obj_set_flex_grow(text, 1);
            lv_label_set_long_mode(text, LV_LABEL_LONG_DOT);
            lv_obj_set_style_text_font(text, ui_font(20), LV_PART_MAIN);
            lv_obj_set_style_text_color(text, lv_color_hex(NOTE_INK), LV_PART_MAIN);
            s_note_texts[index] = text;

            lv_obj_t *date = lv_label_create(slot);
            lv_obj_set_style_text_font(date, ui_font(14), LV_PART_MAIN);
            lv_obj_set_style_text_color(date, lv_color_hex(NOTE_INK), LV_PART_MAIN);
            lv_obj_set_style_text_opa(date, LV_OPA_50, LV_PART_MAIN);
            s_note_dates[index] = date;
        }
    }

    s_empty_state = lv_obj_create(root);
    lv_obj_remove_style_all(s_empty_state);
    lv_obj_set_scrollable(s_empty_state, false);
    lv_obj_set_width(s_empty_state, LV_PCT(100));
    lv_obj_set_flex_grow(s_empty_state, 1);
    lv_obj_set_flex_flow(s_empty_state, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_empty_state, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_empty_state, 18, LV_PART_MAIN);
    ui_icon(s_empty_state, LV_SYMBOL_FILE, 72, theme->muted);
    lv_obj_t *message = ui_label_i18n(s_empty_state, STR_NOTES_EMPTY, 22, theme->muted);
    lv_obj_set_width(message, 640);
    lv_obj_set_style_text_align(message, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
}

lv_obj_t *app_notes_create(lv_obj_t *parent)
{
    s_chinese = i18n_language() == UI_LANG_ZH;
    s_board = NULL;
    s_empty_state = NULL;
    s_count_label = NULL;
    s_add_button = NULL;
    s_editor_overlay = NULL;
    s_editor_paper = NULL;
    s_editor_textarea = NULL;
    s_editor_keyboard = NULL;
    s_editor_index = -1;
    s_editor_open = false;
    memset(s_note_slots, 0, sizeof(s_note_slots));
    memset(s_note_texts, 0, sizeof(s_note_texts));
    memset(s_note_dates, 0, sizeof(s_note_dates));
    memset(s_swatches, 0, sizeof(s_swatches));

    s_note_count = 0;
    if (notes_storage_init() == ESP_OK) {
        if (!notes_storage_load(s_notes, &s_note_count)) {
            ESP_LOGW(TAG, "Could not load sticky notes");
            s_note_count = 0;
        }
    }

    lv_obj_t *root = lv_obj_create(parent);
    ui_apply_screen(root);
    lv_obj_set_scrollable(root, false);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_pad_all(root, 20, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(root, 16, LV_PART_MAIN);
    notes_build_ui(root);
    notes_draw_board();
    return root;
}

void app_notes_close(void)
{
    if (s_editor_open) {
        note_editor_save_current(false);
        note_editor_close();
    }
    s_board = NULL;
    s_empty_state = NULL;
    s_count_label = NULL;
    s_add_button = NULL;
    memset(s_note_slots, 0, sizeof(s_note_slots));
    memset(s_note_texts, 0, sizeof(s_note_texts));
    memset(s_note_dates, 0, sizeof(s_note_dates));
}
