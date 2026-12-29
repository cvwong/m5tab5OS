#include "app_calendar.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "theme.h"
#include "ui_kit.h"

static const char *const s_months_en[] = {
    "January", "February", "March",     "April",   "May",      "June",
    "July",    "August",   "September", "October", "November", "December",
};
static const char *const s_months_zh[] = {
    "1月", "2月", "3月", "4月", "5月", "6月",
    "7月", "8月", "9月", "10月", "11月", "12月",
};
static const char *const s_weekdays_en_short[] = {
    "SU", "MO", "TU", "WE", "TH", "FR", "SA",
};
static const char *const s_weekdays_en_full[] = {
    "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday",
};
static const char *const s_weekdays_zh_short[] = {
    "日", "一", "二", "三", "四", "五", "六",
};
static const char *const s_weekdays_zh_full[] = {
    "星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六",
};

static lv_obj_t *s_card;
static lv_obj_t *s_month_label;
static lv_obj_t *s_today_label;
static lv_obj_t *s_day_cells[42];
static lv_obj_t *s_day_labels[42];
static bool s_chinese;
static int s_week_start;
static int s_view_year;
static int s_view_month;
static int s_last_year;
static int s_last_month;
static int s_last_day;

static bool is_leap_year(int year)
{
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static int days_in_month(int year, int month)
{
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) {
        return 30;
    }
    if (month == 2 && is_leap_year(year)) {
        return 29;
    }
    return days[month - 1];
}

/* 0 = Sunday ... 6 = Saturday. */
static int weekday_of(int year, int month, int day)
{
    static const int offsets[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (month < 3) {
        year -= 1;
    }
    return (year + year / 4 - year / 100 + year / 400 + offsets[month - 1] + day) % 7;
}

static void current_date(int *year, int *month, int *day)
{
    time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    *year = local.tm_year + 1900;
    *month = local.tm_mon + 1;
    *day = local.tm_mday;
}

static void format_month(char *buffer, size_t size, int year, int month)
{
    if (month < 1 || month > 12) {
        buffer[0] = '\0';
        return;
    }
    if (s_chinese) {
        snprintf(buffer, size, "%d年%s", year, s_months_zh[month - 1]);
    } else {
        snprintf(buffer, size, "%s %d", s_months_en[month - 1], year);
    }
}

static void format_full_date(char *buffer, size_t size, int year, int month, int day, int weekday)
{
    if (month < 1 || month > 12 || weekday < 0 || weekday > 6) {
        buffer[0] = '\0';
        return;
    }
    if (s_chinese) {
        snprintf(buffer, size, "%d年%s%d日 %s", year, s_months_zh[month - 1], day,
                 s_weekdays_zh_full[weekday]);
    } else {
        snprintf(buffer, size, "%s, %s %d, %d", s_weekdays_en_full[weekday],
                 s_months_en[month - 1], day, year);
    }
}

static void calendar_draw_month(void);

static void calendar_update_today(void)
{
    int year = 0;
    int month = 0;
    int day = 0;
    current_date(&year, &month, &day);
    char text[80];
    format_full_date(text, sizeof(text), year, month, day, weekday_of(year, month, day));
    if (s_today_label != NULL) {
        ui_label_set_text(s_today_label, text);
    }
    s_last_year = year;
    s_last_month = month;
    s_last_day = day;
}

static void calendar_draw_month(void)
{
    char title[48];
    format_month(title, sizeof(title), s_view_year, s_view_month);
    if (s_month_label != NULL) {
        ui_label_set_text(s_month_label, title);
    }

    int today_year = 0;
    int today_month = 0;
    int today_day = 0;
    current_date(&today_year, &today_month, &today_day);

    const theme_palette_t *theme = theme_palette();
    int first = (weekday_of(s_view_year, s_view_month, 1) - s_week_start + 7) % 7;
    int days = days_in_month(s_view_year, s_view_month);
    int prev_year = s_view_year;
    int prev_month = s_view_month - 1;
    if (prev_month < 1) {
        prev_month = 12;
        prev_year--;
    }
    int prev_days = days_in_month(prev_year, prev_month);

    for (int i = 0; i < 42; ++i) {
        int number = i - first + 1;
        int day_number = 0;
        bool current_month = false;
        bool adjacent = false;
        if (number < 1) {
            day_number = prev_days + number;
            adjacent = true;
        } else if (number > days) {
            day_number = number - days;
            adjacent = true;
        } else {
            day_number = number;
            current_month = true;
        }

        lv_obj_t *cell = s_day_cells[i];
        lv_obj_t *label = s_day_labels[i];
        if (cell == NULL || label == NULL) {
            continue;
        }

        char text[8];
        snprintf(text, sizeof(text), "%d", day_number);
        lv_label_set_text(label, text);

        bool today = current_month && s_view_year == today_year &&
                     s_view_month == today_month && day_number == today_day;
        if (today) {
            lv_obj_set_style_bg_color(cell, lv_color_hex(theme->accent), LV_PART_MAIN);
            lv_obj_set_style_bg_opa(cell, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_text_color(label, lv_color_hex(theme->on_accent), LV_PART_MAIN);
            lv_obj_set_style_text_opa(label, LV_OPA_COVER, LV_PART_MAIN);
            continue;
        }

        lv_obj_set_style_bg_opa(cell, LV_OPA_TRANSP, LV_PART_MAIN);
        if (adjacent) {
            lv_obj_set_style_text_color(label, lv_color_hex(theme->muted), LV_PART_MAIN);
            lv_obj_set_style_text_opa(label, LV_OPA_50, LV_PART_MAIN);
            continue;
        }

        int weekday = weekday_of(s_view_year, s_view_month, day_number);
        if (weekday == 0 || weekday == 6) {
            lv_obj_set_style_text_color(label, lv_color_hex(theme->muted), LV_PART_MAIN);
        } else {
            lv_obj_set_style_text_color(label, lv_color_hex(theme->text), LV_PART_MAIN);
        }
        lv_obj_set_style_text_opa(label, LV_OPA_COVER, LV_PART_MAIN);
    }
}

static void prev_month_clicked(lv_event_t *event)
{
    (void)event;
    s_view_month--;
    if (s_view_month < 1) {
        s_view_month = 12;
        s_view_year--;
    }
    calendar_draw_month();
}

static void next_month_clicked(lv_event_t *event)
{
    (void)event;
    s_view_month++;
    if (s_view_month > 12) {
        s_view_month = 1;
        s_view_year++;
    }
    calendar_draw_month();
}

static void back_to_month_clicked(lv_event_t *event)
{
    (void)event;
    int year = 0;
    int month = 0;
    int day = 0;
    current_date(&year, &month, &day);
    s_view_year = year;
    s_view_month = month;
    calendar_update_today();
    calendar_draw_month();
}

lv_obj_t *app_calendar_create(lv_obj_t *parent)
{
    const theme_palette_t *theme = theme_palette();
    s_card = NULL;
    s_month_label = NULL;
    s_today_label = NULL;
    s_chinese = i18n_language() == UI_LANG_ZH;
    s_week_start = s_chinese ? 1 : 0;

    int year = 0;
    int month = 0;
    int day = 0;
    current_date(&year, &month, &day);
    s_view_year = year;
    s_view_month = month;
    s_last_year = year;
    s_last_month = month;
    s_last_day = day;

    lv_obj_t *root = lv_obj_create(parent);
    ui_apply_screen(root);
    lv_obj_set_scrollable(root, false);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_pad_all(root, 16, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(root, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(root, 16, LV_PART_MAIN);

    lv_obj_t *card = ui_card(root);
    s_card = card;
    lv_obj_set_size(card, 900, LV_PCT(100));
    lv_obj_set_style_pad_all(card, 20, LV_PART_MAIN);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(card, 10, LV_PART_MAIN);

    lv_obj_t *header = lv_obj_create(card);
    lv_obj_remove_style_all(header);
    lv_obj_set_scrollable(header, false);
    lv_obj_set_width(header, LV_PCT(100));
    lv_obj_set_height(header, 52);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(header, 10, LV_PART_MAIN);

    s_month_label = ui_label(header, "", 36, theme->text);
    lv_obj_set_flex_grow(s_month_label, 1);
    ui_button_icon(header, LV_SYMBOL_LEFT, 52, 52, UI_BUTTON_SECONDARY, prev_month_clicked, NULL);
    ui_button_icon(header, LV_SYMBOL_RIGHT, 52, 52, UI_BUTTON_SECONDARY, next_month_clicked, NULL);

    lv_obj_t *today_row = lv_obj_create(card);
    lv_obj_remove_style_all(today_row);
    lv_obj_set_scrollable(today_row, false);
    lv_obj_set_width(today_row, LV_PCT(100));
    lv_obj_set_height(today_row, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(today_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(today_row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(today_row, 8, LV_PART_MAIN);
    ui_label_i18n(today_row, STR_TODAY, 18, theme->accent);
    s_today_label = ui_label(today_row, "", 18, theme->muted);

    lv_obj_t *weekdays = lv_obj_create(card);
    lv_obj_remove_style_all(weekdays);
    lv_obj_set_scrollable(weekdays, false);
    lv_obj_set_width(weekdays, LV_PCT(100));
    lv_obj_set_height(weekdays, 28);
    lv_obj_set_flex_flow(weekdays, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(weekdays, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(weekdays, 8, LV_PART_MAIN);
    for (int i = 0; i < 7; ++i) {
        lv_obj_t *label = lv_label_create(weekdays);
        lv_obj_set_flex_grow(label, 1);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_set_style_text_font(label, ui_font(16), LV_PART_MAIN);
        lv_obj_set_style_text_color(label, lv_color_hex(theme->muted), LV_PART_MAIN);
        int weekday = (s_week_start + i) % 7;
        lv_label_set_text(label, s_chinese ? s_weekdays_zh_short[weekday]
                                           : s_weekdays_en_short[weekday]);
    }

    lv_obj_t *grid = lv_obj_create(card);
    lv_obj_remove_style_all(grid);
    lv_obj_set_scrollable(grid, false);
    lv_obj_set_width(grid, LV_PCT(100));
    lv_obj_set_flex_grow(grid, 1);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(grid, 8, LV_PART_MAIN);
    for (int row = 0; row < 6; ++row) {
        lv_obj_t *row_obj = lv_obj_create(grid);
        lv_obj_remove_style_all(row_obj);
        lv_obj_set_scrollable(row_obj, false);
        lv_obj_set_width(row_obj, LV_PCT(100));
        lv_obj_set_flex_grow(row_obj, 1);
        lv_obj_set_flex_flow(row_obj, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_column(row_obj, 8, LV_PART_MAIN);
        for (int col = 0; col < 7; ++col) {
            int index = row * 7 + col;
            lv_obj_t *cell = lv_obj_create(row_obj);
            lv_obj_remove_style_all(cell);
            lv_obj_set_scrollable(cell, false);
            lv_obj_set_flex_grow(cell, 1);
            lv_obj_set_height(cell, LV_PCT(100));
            lv_obj_set_style_radius(cell, 16, LV_PART_MAIN);
            lv_obj_set_style_bg_opa(cell, LV_OPA_TRANSP, LV_PART_MAIN);
            s_day_cells[index] = cell;

            lv_obj_t *label = lv_label_create(cell);
            lv_obj_center(label);
            lv_obj_set_style_text_font(label, ui_display_font(24), LV_PART_MAIN);
            s_day_labels[index] = label;
        }
    }

    lv_obj_t *back = ui_button_i18n(card, STR_CALENDAR_BACK_TO_MONTH, 200, 50,
                                    UI_BUTTON_SECONDARY, back_to_month_clicked, NULL);
    lv_obj_set_width(back, LV_PCT(100));

    calendar_update_today();
    calendar_draw_month();
    return root;
}

void app_calendar_tick(void)
{
    if (s_card == NULL) {
        return;
    }
    int year = 0;
    int month = 0;
    int day = 0;
    current_date(&year, &month, &day);
    if (year != s_last_year || month != s_last_month || day != s_last_day) {
        calendar_update_today();
        calendar_draw_month();
    }
}

void app_calendar_close(void)
{
    s_card = NULL;
    s_month_label = NULL;
    s_today_label = NULL;
    memset(s_day_cells, 0, sizeof(s_day_cells));
    memset(s_day_labels, 0, sizeof(s_day_labels));
}
