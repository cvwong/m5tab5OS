#include "app_home.h"

#include <stddef.h>

#include "app.h"
#include "app_registry.h"
#include "app_shell.h"
#include "theme.h"
#include "ui_kit.h"

static void tile_clicked(lv_event_t *event)
{
    const app_descriptor_t *app = (const app_descriptor_t *)lv_event_get_user_data(event);
    if (app != NULL) {
        app_shell_open(app->id);
    }
}

static lv_obj_t *create_tile(lv_obj_t *parent, const app_descriptor_t *app)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *tile = lv_button_create(parent);
    lv_obj_set_scrollable(tile, false);
    lv_obj_set_size(tile, 216, 150);
    lv_obj_set_style_bg_color(tile, lv_color_hex(theme->panel), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(tile, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(tile, lv_color_hex(theme->border), LV_PART_MAIN);
    lv_obj_set_style_border_width(tile, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(tile, 18, LV_PART_MAIN);
    lv_obj_set_style_pad_all(tile, 18, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(tile, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(tile, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(tile, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_add_event_cb(tile, tile_clicked, LV_EVENT_CLICKED, (void *)app);

    ui_icon(tile, app->icon, 32, app->color);

    lv_obj_t *name = ui_label_i18n(tile, app->title, 20, theme->text);
    lv_obj_set_style_max_width(name, 180, LV_PART_MAIN);
    lv_obj_set_width(name, 180);
    lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
    return tile;
}

lv_obj_t *app_home_create(lv_obj_t *parent)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *root = lv_obj_create(parent);
    lv_obj_remove_style_all(root);
    lv_obj_set_scrollable(root, false);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(root, lv_color_hex(theme->bg), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 22, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 18, LV_PART_MAIN);

    lv_obj_t *heading = ui_label_i18n(root, STR_APPLICATIONS, 28, theme->text);
    lv_obj_set_style_pad_left(heading, 4, LV_PART_MAIN);

    lv_obj_t *grid = lv_obj_create(root);
    lv_obj_remove_style_all(grid);
    lv_obj_set_width(grid, LV_PCT(100));
    lv_obj_set_height(grid, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(grid, false);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(grid, 18, LV_PART_MAIN);
    lv_obj_set_style_pad_column(grid, 18, LV_PART_MAIN);

    size_t count = 0;
    const app_descriptor_t *apps = app_registry_all(&count);
    for (size_t i = 0; i < count; ++i) {
        if (apps[i].show_in_home) {
            create_tile(grid, &apps[i]);
        }
    }
    return root;
}
