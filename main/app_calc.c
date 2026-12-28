#include "app_calc.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "theme.h"
#include "ui_kit.h"

#define CALC_EXPR_SIZE 64

static char s_expression[CALC_EXPR_SIZE];
static bool s_result_shown;
static lv_obj_t *s_expression_label;
static lv_obj_t *s_result_label;

static bool parse_expression(const char **cursor, double *value);

static void parse_spaces(const char **cursor)
{
    while (isspace((unsigned char)**cursor)) {
        (*cursor)++;
    }
}

static bool parse_number(const char **cursor, double *value)
{
    parse_spaces(cursor);
    char *end = NULL;
    double parsed = strtod(*cursor, &end);
    if (end == *cursor) {
        return false;
    }
    *cursor = end;
    *value = parsed;
    return true;
}

static bool parse_factor(const char **cursor, double *value)
{
    parse_spaces(cursor);
    if (**cursor == '+') {
        (*cursor)++;
        return parse_factor(cursor, value);
    }
    if (**cursor == '-') {
        (*cursor)++;
        if (!parse_factor(cursor, value)) {
            return false;
        }
        *value = -*value;
        return true;
    }
    if (**cursor == '(') {
        (*cursor)++;
        if (!parse_expression(cursor, value)) {
            return false;
        }
        parse_spaces(cursor);
        if (**cursor != ')') {
            return false;
        }
        (*cursor)++;
        return true;
    }
    return parse_number(cursor, value);
}

static bool parse_term(const char **cursor, double *value)
{
    if (!parse_factor(cursor, value)) {
        return false;
    }
    for (;;) {
        parse_spaces(cursor);
        char op = **cursor;
        if (op != '*' && op != '/') {
            break;
        }
        (*cursor)++;
        double rhs = 0;
        if (!parse_factor(cursor, &rhs)) {
            return false;
        }
        if (op == '/' && rhs == 0) {
            return false;
        }
        *value = (op == '*') ? (*value * rhs) : (*value / rhs);
    }
    return true;
}

static bool parse_expression(const char **cursor, double *value)
{
    if (!parse_term(cursor, value)) {
        return false;
    }
    for (;;) {
        parse_spaces(cursor);
        char op = **cursor;
        if (op != '+' && op != '-') {
            break;
        }
        (*cursor)++;
        double rhs = 0;
        if (!parse_term(cursor, &rhs)) {
            return false;
        }
        *value = (op == '+') ? (*value + rhs) : (*value - rhs);
    }
    return true;
}

static bool evaluate(const char *expression, double *result)
{
    const char *cursor = expression;
    parse_spaces(&cursor);
    if (*cursor == '\0') {
        return false;
    }
    if (!parse_expression(&cursor, result)) {
        return false;
    }
    parse_spaces(&cursor);
    return *cursor == '\0' && isfinite(*result);
}

static void set_expression(const char *text)
{
    snprintf(s_expression, sizeof(s_expression), "%s", text);
    ui_label_set_text(s_expression_label, s_expression[0] ? s_expression : "0");
}

static void set_result(const char *text)
{
    ui_label_set_text(s_result_label, text);
}

static void calculate(void)
{
    double result = 0;
    if (!evaluate(s_expression, &result)) {
        set_result(i18n(STR_CALC_ERROR));
        return;
    }

    char formatted[48];
    snprintf(formatted, sizeof(formatted), "%.10g", result);
    set_result(formatted);
    s_result_shown = true;
}

static void key_pressed(lv_event_t *event)
{
    const char *key = (const char *)lv_event_get_user_data(event);
    if (key == NULL) {
        return;
    }

    if (strcmp(key, "C") == 0) {
        s_result_shown = false;
        set_result("");
        set_expression("");
        return;
    }

    if (strcmp(key, "DEL") == 0) {
        s_result_shown = false;
        set_result("");
        size_t length = strlen(s_expression);
        if (length > 0) {
            s_expression[length - 1] = '\0';
            set_expression(s_expression);
        }
        return;
    }

    if (strcmp(key, "=") == 0) {
        calculate();
        return;
    }

    bool is_operator = strcmp(key, "+") == 0 || strcmp(key, "-") == 0 ||
                       strcmp(key, "*") == 0 || strcmp(key, "/") == 0;

    if (s_result_shown) {
        if (is_operator) {
            snprintf(s_expression, sizeof(s_expression), "%s", lv_label_get_text(s_result_label));
        } else {
            s_expression[0] = '\0';
        }
        s_result_shown = false;
        set_result("");
    }

    size_t length = strlen(s_expression);
    if (length + strlen(key) >= sizeof(s_expression)) {
        return;
    }
    strncat(s_expression, key, sizeof(s_expression) - length - 1);
    set_expression(s_expression);
}

static lv_obj_t *make_key(lv_obj_t *parent, const char *text, ui_button_style_t style,
                          const char *key)
{
    lv_obj_t *button = ui_button(parent, text, 280, 86, style, key_pressed, (void *)key);
    lv_obj_t *label = ui_button_label(button);
    if (label != NULL) {
        lv_obj_set_style_text_font(label, ui_display_font(32), LV_PART_MAIN);
    }
    return button;
}

lv_obj_t *app_calc_create(lv_obj_t *parent)
{
    const theme_palette_t *theme = theme_palette();
    s_expression[0] = '\0';
    s_result_shown = false;

    lv_obj_t *root = lv_obj_create(parent);
    lv_obj_remove_style_all(root);
    lv_obj_set_scrollable(root, false);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(root, lv_color_hex(theme->bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 12, LV_PART_MAIN);

    lv_obj_t *display = ui_panel(root, theme->panel);
    lv_obj_set_width(display, LV_PCT(100));
    lv_obj_set_height(display, 116);
    lv_obj_set_flex_flow(display, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(display, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END,
                          LV_FLEX_ALIGN_END);

    s_expression_label = ui_label(display, "0", 28, theme->muted);
    lv_obj_set_style_text_font(s_expression_label, ui_display_font(28), LV_PART_MAIN);
    lv_obj_set_width(s_expression_label, LV_PCT(100));
    lv_obj_set_style_text_align(s_expression_label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_label_set_long_mode(s_expression_label, LV_LABEL_LONG_SCROLL_CIRCULAR);

    s_result_label = ui_label(display, "", 32, theme->text);
    lv_obj_set_style_text_font(s_result_label, ui_display_font(32), LV_PART_MAIN);
    lv_obj_set_width(s_result_label, LV_PCT(100));
    lv_obj_set_style_text_align(s_result_label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);

    lv_obj_t *keys = lv_obj_create(root);
    lv_obj_remove_style_all(keys);
    lv_obj_set_width(keys, LV_PCT(100));
    lv_obj_set_flex_grow(keys, 1);
    lv_obj_set_scrollable(keys, false);
    lv_obj_set_flex_flow(keys, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(keys, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(keys, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_column(keys, 10, LV_PART_MAIN);

    static const char *const labels[] = {
        "C", "(", ")", "/",
        "7", "8", "9", "*",
        "4", "5", "6", "-",
        "1", "2", "3", "+",
        "0", ".", "DEL", "=",
    };
    for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); ++i) {
        ui_button_style_t style = UI_BUTTON_SECONDARY;
        if (strcmp(labels[i], "=") == 0) {
            style = UI_BUTTON_PRIMARY;
        } else if (strcmp(labels[i], "C") == 0) {
            style = UI_BUTTON_DANGER;
        }
        make_key(keys, labels[i], style, labels[i]);
    }
    return root;
}
