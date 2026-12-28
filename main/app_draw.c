#include "app_draw.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "app.h"
#include "driver/jpeg_encode.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "font8x8_basic.h"
#include "storage.h"
#include "theme.h"
#include "ui_kit.h"
#include "ui_prompt.h"

#define DRAW_W 800
#define DRAW_H 450
#define DRAW_PIXELS (DRAW_W * DRAW_H)
#define DRAW_LAYERS 3
#define DRAW_MAX_UNDO 6

#define DRAW_PALETTE_COUNT 16

typedef enum {
    TOOL_BRUSH = 0,
    TOOL_ERASER,
    TOOL_SELECT,
    TOOL_LINE,
    TOOL_RECT,
    TOOL_ELLIPSE,
    TOOL_TEXT,
    TOOL_COUNT,
} draw_tool_t;

typedef struct {
    int layer;
    uint32_t *pixels;
} history_entry_t;

static const char *TAG = "app_draw";

static const uint32_t s_palette[DRAW_PALETTE_COUNT] = {
    0xFF000000, 0xFFFFFFFF, 0xFF7F7F7F, 0xFFC0C0C0,
    0xFFE53935, 0xFFFB8C00, 0xFFFDD835, 0xFF43A047,
    0xFF00897B, 0xFF1E88E5, 0xFF3949AB, 0xFF8E24AA,
    0xFFD81B60, 0xFF8D6E63, 0xFF00ACC1, 0xFF9E9E9E,
};

static const i18n_str_t s_tool_names[TOOL_COUNT] = {
    STR_DRAW_BRUSH, STR_DRAW_ERASER, STR_DRAW_SELECT, STR_DRAW_LINE,
    STR_DRAW_RECT, STR_DRAW_ELLIPSE, STR_DRAW_TEXT,
};

static const char *const s_tool_glyphs[TOOL_COUNT] = {
    "B", "E", "S", "L", "R", "O", "T",
};

static const i18n_str_t s_layer_names[DRAW_LAYERS] = {
    STR_DRAW_LAYER_BG, STR_DRAW_LAYER_1, STR_DRAW_LAYER_2,
};

static uint32_t *s_layers[DRAW_LAYERS];
static bool s_layer_visible[DRAW_LAYERS];
static int s_active_layer;
static uint32_t *s_composite;
static uint16_t *s_display;
static lv_image_dsc_t s_image_dsc;
static bool s_engine_ready;
static bool s_engine_allocated;

static history_entry_t s_undo[DRAW_MAX_UNDO];
static int s_undo_count;
static history_entry_t s_redo[DRAW_MAX_UNDO];
static int s_redo_count;

static draw_tool_t s_tool = TOOL_BRUSH;
static uint32_t s_color = 0xFF000000;
static int s_brush_size = 8;
static bool s_shape_filled;

static bool s_pointer_down;
static int s_last_x;
static int s_last_y;
static int s_press_x;
static int s_press_y;
static bool s_shape_active;
static const uint32_t *s_shape_base;
static bool s_shape_prev_valid;
static int s_shape_prev_x0;
static int s_shape_prev_y0;
static int s_shape_prev_x1;
static int s_shape_prev_y1;

static bool s_selection_active;
static int s_selection_x;
static int s_selection_y;
static int s_selection_w;
static int s_selection_h;
static int s_selection_start_x;
static int s_selection_start_y;

static int s_text_x;
static int s_text_y;

static lv_obj_t *s_image;
static lv_obj_t *s_selection_box;
static lv_obj_t *s_tool_title;
static lv_obj_t *s_selection_section;
static lv_obj_t *s_filled_row;
static lv_obj_t *s_size_slider;
static lv_obj_t *s_size_value;
static lv_obj_t *s_status;
static lv_obj_t *s_undo_button;
static lv_obj_t *s_redo_button;
static lv_obj_t *s_tool_buttons[TOOL_COUNT];
static lv_obj_t *s_swatch_buttons[DRAW_PALETTE_COUNT];
static lv_obj_t *s_layer_name_buttons[DRAW_LAYERS];
static lv_obj_t *s_layer_eye_buttons[DRAW_LAYERS];

static void update_history_buttons(void);
static void update_selection_overlay(void);
static void update_tool_ui(void);
static void update_layer_ui(void);
static void update_swatch_ui(void);
static void clear_selection(void);
static void composite_all(void);
static void composite_region(int x0, int y0, int x1, int y1);

static int clamp_int(int value, int low, int high)
{
    if (value < low) {
        return low;
    }
    if (value > high) {
        return high;
    }
    return value;
}

static void *alloc_buffer(size_t bytes)
{
    void *buffer = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buffer == NULL) {
        buffer = malloc(bytes);
    }
    return buffer;
}

static bool engine_ensure(void)
{
    if (s_engine_allocated) {
        return s_engine_ready;
    }
    s_engine_allocated = true;

    for (int i = 0; i < DRAW_LAYERS; ++i) {
        s_layers[i] = (uint32_t *)alloc_buffer(DRAW_PIXELS * sizeof(uint32_t));
    }
    s_composite = (uint32_t *)alloc_buffer(DRAW_PIXELS * sizeof(uint32_t));
    s_display = (uint16_t *)alloc_buffer(DRAW_PIXELS * sizeof(uint16_t));
    if (s_layers[0] == NULL || s_layers[1] == NULL || s_layers[2] == NULL ||
        s_composite == NULL || s_display == NULL) {
        for (int i = 0; i < DRAW_LAYERS; ++i) {
            free(s_layers[i]);
            s_layers[i] = NULL;
        }
        free(s_composite);
        free(s_display);
        s_composite = NULL;
        s_display = NULL;
        s_engine_allocated = false;
        s_engine_ready = false;
        return false;
    }

    memset(s_layers[0], 0xFF, DRAW_PIXELS * sizeof(uint32_t));
    memset(s_layers[1], 0x00, DRAW_PIXELS * sizeof(uint32_t));
    memset(s_layers[2], 0x00, DRAW_PIXELS * sizeof(uint32_t));
    for (int i = 0; i < DRAW_LAYERS; ++i) {
        s_layer_visible[i] = true;
    }
    s_active_layer = 0;

    memset(&s_image_dsc, 0, sizeof(s_image_dsc));
    s_image_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_image_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_image_dsc.header.w = DRAW_W;
    s_image_dsc.header.h = DRAW_H;
    s_image_dsc.header.stride = DRAW_W * 2;
    s_image_dsc.data_size = DRAW_PIXELS * 2;
    s_image_dsc.data = (const uint8_t *)s_display;
    s_engine_ready = true;
    return true;
}

static void history_free_entry(history_entry_t *entry)
{
    if (entry->pixels != NULL) {
        free(entry->pixels);
        entry->pixels = NULL;
    }
}

static void history_clear(void)
{
    for (int i = 0; i < s_undo_count; ++i) {
        history_free_entry(&s_undo[i]);
    }
    for (int i = 0; i < s_redo_count; ++i) {
        history_free_entry(&s_redo[i]);
    }
    s_undo_count = 0;
    s_redo_count = 0;
    update_history_buttons();
}

static bool history_push(void)
{
    uint32_t *copy = (uint32_t *)alloc_buffer(DRAW_PIXELS * sizeof(uint32_t));
    if (copy == NULL) {
        return false;
    }
    memcpy(copy, s_layers[s_active_layer], DRAW_PIXELS * sizeof(uint32_t));

    for (int i = 0; i < s_redo_count; ++i) {
        history_free_entry(&s_redo[i]);
    }
    s_redo_count = 0;

    if (s_undo_count == DRAW_MAX_UNDO) {
        history_free_entry(&s_undo[0]);
        memmove(&s_undo[0], &s_undo[1], (DRAW_MAX_UNDO - 1) * sizeof(s_undo[0]));
        s_undo_count--;
    }
    s_undo[s_undo_count].layer = s_active_layer;
    s_undo[s_undo_count].pixels = copy;
    s_undo_count++;
    update_history_buttons();
    return true;
}

static const uint32_t *history_top_pixels(void)
{
    if (s_undo_count == 0) {
        return NULL;
    }
    return s_undo[s_undo_count - 1].pixels;
}

static void history_restore_from(const uint32_t *pixels)
{
    if (pixels != NULL) {
        memcpy(s_layers[s_active_layer], pixels, DRAW_PIXELS * sizeof(uint32_t));
    }
}

static void history_undo(void)
{
    if (s_undo_count == 0) {
        return;
    }
    history_entry_t entry = s_undo[s_undo_count - 1];
    uint32_t *redo_copy = (uint32_t *)alloc_buffer(DRAW_PIXELS * sizeof(uint32_t));
    if (redo_copy == NULL) {
        return;
    }
    memcpy(redo_copy, s_layers[entry.layer], DRAW_PIXELS * sizeof(uint32_t));
    s_undo_count--;
    s_redo[s_redo_count].layer = entry.layer;
    s_redo[s_redo_count].pixels = redo_copy;
    s_redo_count++;
    memcpy(s_layers[entry.layer], entry.pixels, DRAW_PIXELS * sizeof(uint32_t));
    history_free_entry(&entry);
    s_active_layer = s_redo[s_redo_count - 1].layer;
    s_pointer_down = false;
    s_shape_active = false;
    s_shape_base = NULL;
    clear_selection();
    composite_all();
    update_history_buttons();
    update_layer_ui();
}

static void history_redo(void)
{
    if (s_redo_count == 0) {
        return;
    }
    history_entry_t entry = s_redo[s_redo_count - 1];
    uint32_t *undo_copy = (uint32_t *)alloc_buffer(DRAW_PIXELS * sizeof(uint32_t));
    if (undo_copy == NULL) {
        return;
    }
    memcpy(undo_copy, s_layers[entry.layer], DRAW_PIXELS * sizeof(uint32_t));
    s_redo_count--;

    if (s_undo_count == DRAW_MAX_UNDO) {
        history_free_entry(&s_undo[0]);
        memmove(&s_undo[0], &s_undo[1], (DRAW_MAX_UNDO - 1) * sizeof(s_undo[0]));
        s_undo_count--;
    }
    s_undo[s_undo_count].layer = entry.layer;
    s_undo[s_undo_count].pixels = undo_copy;
    s_undo_count++;
    memcpy(s_layers[entry.layer], entry.pixels, DRAW_PIXELS * sizeof(uint32_t));
    history_free_entry(&entry);
    s_active_layer = entry.layer;
    s_pointer_down = false;
    s_shape_active = false;
    s_shape_base = NULL;
    clear_selection();
    composite_all();
    update_history_buttons();
    update_layer_ui();
}

static inline uint32_t blend_over(uint32_t dst, uint32_t src)
{
    unsigned alpha = src >> 24;
    if (alpha == 0) {
        return dst;
    }
    if (alpha == 255) {
        return src;
    }
    unsigned inv = 255 - alpha;
    unsigned sr = (src >> 16) & 0xff;
    unsigned sg = (src >> 8) & 0xff;
    unsigned sb = src & 0xff;
    unsigned dr = (dst >> 16) & 0xff;
    unsigned dg = (dst >> 8) & 0xff;
    unsigned db = dst & 0xff;
    unsigned r = (sr * alpha + dr * inv) / 255;
    unsigned g = (sg * alpha + dg * inv) / 255;
    unsigned b = (sb * alpha + db * inv) / 255;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static void composite_region(int x0, int y0, int x1, int y1)
{
    if (!s_engine_ready) {
        return;
    }
    x0 = clamp_int(x0, 0, DRAW_W - 1);
    y0 = clamp_int(y0, 0, DRAW_H - 1);
    x1 = clamp_int(x1, 0, DRAW_W - 1);
    y1 = clamp_int(y1, 0, DRAW_H - 1);
    if (x0 > x1 || y0 > y1) {
        return;
    }

    for (int y = y0; y <= y1; ++y) {
        size_t row = (size_t)y * DRAW_W;
        for (int x = x0; x <= x1; ++x) {
            size_t index = row + (size_t)x;
            uint32_t dst = 0xFFFFFFFFu;
            for (int layer = 0; layer < DRAW_LAYERS; ++layer) {
                if (!s_layer_visible[layer]) {
                    continue;
                }
                uint32_t src = s_layers[layer][index];
                dst = blend_over(dst, src);
            }
            s_composite[index] = dst;
            uint16_t rgb565 = (uint16_t)(((dst >> 8) & 0xF800u) |
                                         ((dst >> 5) & 0x07E0u) |
                                         ((dst >> 3) & 0x001Fu));
            s_display[index] = rgb565;
        }
    }

    if (s_image != NULL) {
        /* lv_obj_invalidate_area() takes absolute screen coordinates; the
         * dirty rectangle above is in canvas pixels. */
        lv_area_t image_coords;
        lv_obj_get_coords(s_image, &image_coords);
        lv_area_t area = {
            .x1 = image_coords.x1 + x0,
            .y1 = image_coords.y1 + y0,
            .x2 = image_coords.x1 + x1,
            .y2 = image_coords.y1 + y1,
        };
        lv_obj_invalidate_area(s_image, &area);
    }
}

static void composite_all(void)
{
    composite_region(0, 0, DRAW_W - 1, DRAW_H - 1);
}

static inline void set_pixel(uint32_t *layer, int x, int y, uint32_t color)
{
    if (x >= 0 && x < DRAW_W && y >= 0 && y < DRAW_H) {
        layer[(size_t)y * DRAW_W + (size_t)x] = color;
    }
}

static void brush_bounds(int cx, int cy, int diameter, int *x0, int *y0, int *x1, int *y1)
{
    int radius = diameter / 2 + 2;
    *x0 = cx - radius;
    *y0 = cy - radius;
    *x1 = cx + radius;
    *y1 = cy + radius;
}

static void stamp_brush(uint32_t *layer, int cx, int cy, int diameter, uint32_t color)
{
    if (diameter < 1) {
        diameter = 1;
    }
    float radius = diameter / 2.0f;
    int extent = diameter / 2 + 1;
    for (int y = cy - extent; y <= cy + extent; ++y) {
        if (y < 0 || y >= DRAW_H) {
            continue;
        }
        for (int x = cx - extent; x <= cx + extent; ++x) {
            if (x < 0 || x >= DRAW_W) {
                continue;
            }
            float dx = (float)(x - cx);
            float dy = (float)(y - cy);
            if (dx * dx + dy * dy <= radius * radius) {
                set_pixel(layer, x, y, color);
            }
        }
    }
}

static void brush_line(uint32_t *layer, int x0, int y0, int x1, int y1, int diameter,
                       uint32_t color)
{
    int dx = abs(x1 - x0);
    int sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int error = dx + dy;
    for (;;) {
        stamp_brush(layer, x0, y0, diameter, color);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        int e2 = error * 2;
        if (e2 >= dy) {
            error += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            error += dx;
            y0 += sy;
        }
    }
}

static void fill_rectangle(uint32_t *layer, int x0, int y0, int x1, int y1, uint32_t color)
{
    if (x0 > x1) {
        int tmp = x0;
        x0 = x1;
        x1 = tmp;
    }
    if (y0 > y1) {
        int tmp = y0;
        y0 = y1;
        y1 = tmp;
    }
    x0 = clamp_int(x0, 0, DRAW_W - 1);
    x1 = clamp_int(x1, 0, DRAW_W - 1);
    y0 = clamp_int(y0, 0, DRAW_H - 1);
    y1 = clamp_int(y1, 0, DRAW_H - 1);
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            set_pixel(layer, x, y, color);
        }
    }
}

static void draw_shape(uint32_t *layer, int x0, int y0, int x1, int y1, uint32_t color)
{
    if (s_tool == TOOL_LINE) {
        brush_line(layer, x0, y0, x1, y1, s_brush_size, color);
        return;
    }
    if (x0 > x1) {
        int tmp = x0;
        x0 = x1;
        x1 = tmp;
    }
    if (y0 > y1) {
        int tmp = y0;
        y0 = y1;
        y1 = tmp;
    }

    if (s_tool == TOOL_RECT) {
        if (s_shape_filled) {
            fill_rectangle(layer, x0, y0, x1, y1, color);
        } else {
            int thickness = s_brush_size / 2 + 1;
            fill_rectangle(layer, x0, y0, x1, y0 + thickness - 1, color);
            fill_rectangle(layer, x0, y1 - thickness + 1, x1, y1, color);
            fill_rectangle(layer, x0, y0, x0 + thickness - 1, y1, color);
            fill_rectangle(layer, x1 - thickness + 1, y0, x1, y1, color);
        }
        return;
    }

    if (s_tool == TOOL_ELLIPSE) {
        float width = (float)(x1 - x0 + 1);
        float height = (float)(y1 - y0 + 1);
        float cx = (float)x0 + (width - 1.0f) / 2.0f;
        float cy = (float)y0 + (height - 1.0f) / 2.0f;
        float rx = width / 2.0f;
        float ry = height / 2.0f;
        if (rx < 0.5f || ry < 0.5f) {
            brush_line(layer, x0, y0, x1, y1, s_brush_size, color);
            return;
        }
        float thickness = s_brush_size / 2.0f + 1.0f;
        float inner = 1.0f - thickness / fminf(rx, ry);
        if (inner < 0.0f) {
            inner = 0.0f;
        }
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                float nx = ((float)x - cx) / rx;
                float ny = ((float)y - cy) / ry;
                float distance = sqrtf(nx * nx + ny * ny);
                if (distance <= 1.0f && (s_shape_filled || distance >= inner)) {
                    set_pixel(layer, x, y, color);
                }
            }
        }
    }
}

static void shape_bounds(int x0, int y0, int x1, int y1, int *bx0, int *by0, int *bx1, int *by1)
{
    int pad = 0;
    if (s_tool == TOOL_LINE) {
        pad = s_brush_size / 2 + 2;
    } else {
        pad = 0;
    }
    *bx0 = (x0 < x1 ? x0 : x1) - pad;
    *by0 = (y0 < y1 ? y0 : y1) - pad;
    *bx1 = (x0 > x1 ? x0 : x1) + pad;
    *by1 = (y0 > y1 ? y0 : y1) + pad;
}

static bool point_from_event(lv_event_t *event, int *x, int *y)
{
    if (s_image == NULL) {
        return false;
    }
    lv_indev_t *indev = lv_event_get_indev(event);
    if (indev == NULL) {
        return false;
    }
    lv_point_t point;
    lv_indev_get_point(indev, &point);
    lv_area_t coords;
    lv_obj_get_coords(s_image, &coords);
    *x = clamp_int((int)point.x - coords.x1, 0, DRAW_W - 1);
    *y = clamp_int((int)point.y - coords.y1, 0, DRAW_H - 1);
    return true;
}

static void update_selection_overlay(void)
{
    if (s_selection_box == NULL) {
        return;
    }
    if (s_selection_active && s_selection_w > 0 && s_selection_h > 0) {
        lv_obj_set_pos(s_selection_box, s_selection_x, s_selection_y);
        lv_obj_set_size(s_selection_box, s_selection_w, s_selection_h);
        lv_obj_set_hidden(s_selection_box, false);
    } else {
        lv_obj_set_hidden(s_selection_box, true);
    }
}

static void clear_selection(void)
{
    s_selection_active = false;
    s_selection_w = 0;
    s_selection_h = 0;
    update_selection_overlay();
}

static bool selection_valid(void)
{
    return s_selection_active && s_selection_w > 1 && s_selection_h > 1;
}

static void set_selection_clipped(int x, int y, int w, int h)
{
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w - 1;
    int y1 = y + h - 1;
    if (x1 > DRAW_W - 1) {
        x1 = DRAW_W - 1;
    }
    if (y1 > DRAW_H - 1) {
        y1 = DRAW_H - 1;
    }
    if (x1 < x0 || y1 < y0) {
        clear_selection();
        return;
    }
    s_selection_active = true;
    s_selection_x = x0;
    s_selection_y = y0;
    s_selection_w = x1 - x0 + 1;
    s_selection_h = y1 - y0 + 1;
    update_selection_overlay();
}

static uint32_t *copy_region(int x, int y, int w, int h)
{
    uint32_t *buffer = (uint32_t *)alloc_buffer((size_t)w * (size_t)h * sizeof(uint32_t));
    if (buffer == NULL) {
        return NULL;
    }
    for (int row = 0; row < h; ++row) {
        memcpy(buffer + (size_t)row * (size_t)w,
               &s_layers[s_active_layer][(size_t)(y + row) * DRAW_W + (size_t)x],
               (size_t)w * sizeof(uint32_t));
    }
    return buffer;
}

static void clear_region(int x, int y, int w, int h)
{
    for (int row = 0; row < h; ++row) {
        memset(&s_layers[s_active_layer][(size_t)(y + row) * DRAW_W + (size_t)x], 0,
               (size_t)w * sizeof(uint32_t));
    }
}

static void selection_flip(bool horizontal)
{
    if (!selection_valid()) {
        return;
    }
    int x = s_selection_x, y = s_selection_y, w = s_selection_w, h = s_selection_h;
    uint32_t *source = copy_region(x, y, w, h);
    if (source == NULL || !history_push()) {
        free(source);
        return;
    }
    for (int row = 0; row < h; ++row) {
        int sy = horizontal ? row : h - 1 - row;
        for (int col = 0; col < w; ++col) {
            int sx = horizontal ? w - 1 - col : col;
            set_pixel(s_layers[s_active_layer], x + col, y + row,
                      source[(size_t)sy * (size_t)w + (size_t)sx]);
        }
    }
    free(source);
    composite_all();
    update_history_buttons();
}

static void selection_rotate(void)
{
    if (!selection_valid()) {
        return;
    }
    int x = s_selection_x, y = s_selection_y, w = s_selection_w, h = s_selection_h;
    uint32_t *source = copy_region(x, y, w, h);
    if (source == NULL || !history_push()) {
        free(source);
        return;
    }
    clear_region(x, y, w, h);
    int nx = x + w / 2 - h / 2;
    int ny = y + h / 2 - w / 2;
    for (int row = 0; row < h; ++row) {
        for (int col = 0; col < w; ++col) {
            int dx = nx + (h - 1 - row);
            int dy = ny + col;
            set_pixel(s_layers[s_active_layer], dx, dy,
                      source[(size_t)row * (size_t)w + (size_t)col]);
        }
    }
    free(source);
    set_selection_clipped(nx, ny, h, w);
    composite_all();
    update_history_buttons();
}

static void selection_scale(double factor)
{
    if (!selection_valid()) {
        return;
    }
    int x = s_selection_x, y = s_selection_y, w = s_selection_w, h = s_selection_h;
    int nw = (int)((double)w * factor + 0.5);
    int nh = (int)((double)h * factor + 0.5);
    if (nw < 1) {
        nw = 1;
    }
    if (nh < 1) {
        nh = 1;
    }
    uint32_t *source = copy_region(x, y, w, h);
    if (source == NULL || !history_push()) {
        free(source);
        return;
    }
    clear_region(x, y, w, h);
    int nx = x + w / 2 - nw / 2;
    int ny = y + h / 2 - nh / 2;
    for (int row = 0; row < nh; ++row) {
        int sy = row * h / nh;
        for (int col = 0; col < nw; ++col) {
            int sx = col * w / nw;
            set_pixel(s_layers[s_active_layer], nx + col, ny + row,
                      source[(size_t)sy * (size_t)w + (size_t)sx]);
        }
    }
    free(source);
    set_selection_clipped(nx, ny, nw, nh);
    composite_all();
    update_history_buttons();
}

static void selection_delete(void)
{
    if (!selection_valid() || !history_push()) {
        return;
    }
    clear_region(s_selection_x, s_selection_y, s_selection_w, s_selection_h);
    clear_selection();
    composite_all();
    update_history_buttons();
}

static void draw_text_bitmap(uint32_t *layer, const char *text, int x, int y, int scale,
                             uint32_t color)
{
    int cursor_x = x;
    int cursor_y = y;
    for (const unsigned char *cursor = (const unsigned char *)text; *cursor != '\0'; ++cursor) {
        unsigned char c = *cursor;
        if (c == '\n') {
            cursor_x = x;
            cursor_y += 9 * scale;
            continue;
        }
        if (c < 32 || c > 127) {
            cursor_x += 8 * scale;
            continue;
        }
        for (int row = 0; row < 8; ++row) {
            uint8_t bits = font8x8_basic[c][row];
            for (int col = 0; col < 8; ++col) {
                if ((bits & (1u << col)) == 0) {
                    continue;
                }
                for (int sy = 0; sy < scale; ++sy) {
                    for (int sx = 0; sx < scale; ++sx) {
                        set_pixel(layer, cursor_x + col * scale + sx,
                                  cursor_y + row * scale + sy, color);
                    }
                }
            }
        }
        cursor_x += 8 * scale;
    }
}

static bool text_prompt_save(const char *text, void *user_data)
{
    (void)user_data;
    if (text == NULL || text[0] == '\0') {
        return true;
    }
    if (!history_push()) {
        return false;
    }
    int scale = 2 + s_brush_size / 24;
    if (scale > 4) {
        scale = 4;
    }
    draw_text_bitmap(s_layers[s_active_layer], text, s_text_x, s_text_y, scale, s_color);
    composite_all();
    update_history_buttons();
    return true;
}

static bool has_jpeg_extension(const char *name)
{
    size_t length = strlen(name);
    return (length >= 4 && strcasecmp(name + length - 4, ".jpg") == 0) ||
           (length >= 5 && strcasecmp(name + length - 5, ".jpeg") == 0);
}

static bool save_jpeg_file(const char *name)
{
    if (name == NULL || name[0] == '\0' || strcmp(name, ".") == 0 || strcmp(name, "..") == 0 ||
        strchr(name, '/') != NULL || !storage_sd_mounted() || !s_engine_ready) {
        return false;
    }
    char file_name[200];
    size_t name_length = strlen(name);
    if (name_length >= sizeof(file_name)) {
        return false;
    }
    memcpy(file_name, name, name_length + 1);
    if (!has_jpeg_extension(file_name)) {
        if (name_length + 4 >= sizeof(file_name)) {
            return false;
        }
        memcpy(file_name + name_length, ".jpg", 5);
        name_length += 4;
    }

    char path[240];
    size_t root_length = strlen(STORAGE_SD_ROOT);
    if (root_length + 1 + name_length >= sizeof(path)) {
        return false;
    }
    memcpy(path, STORAGE_SD_ROOT, root_length);
    path[root_length] = '/';
    memcpy(path + root_length + 1, file_name, name_length + 1);

    composite_all();

    const size_t input_size = (size_t)DRAW_W * DRAW_H * 3;
    jpeg_encode_memory_alloc_cfg_t input_memory = {
        .buffer_direction = JPEG_ENC_ALLOC_INPUT_BUFFER,
    };
    size_t allocated_input = 0;
    uint8_t *input = (uint8_t *)jpeg_alloc_encoder_mem(input_size, &input_memory,
                                                       &allocated_input);
    jpeg_encode_memory_alloc_cfg_t output_memory = {
        .buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER,
    };
    size_t allocated_output = 0;
    uint8_t *output = (uint8_t *)jpeg_alloc_encoder_mem(input_size * 2, &output_memory,
                                                        &allocated_output);
    if (input == NULL || output == NULL) {
        free(input);
        free(output);
        return false;
    }

    for (size_t i = 0; i < (size_t)DRAW_PIXELS; ++i) {
        uint32_t pixel = s_composite[i];
        input[i * 3] = (uint8_t)(pixel & 0xff);
        input[i * 3 + 1] = (uint8_t)((pixel >> 8) & 0xff);
        input[i * 3 + 2] = (uint8_t)((pixel >> 16) & 0xff);
    }

    jpeg_encoder_handle_t encoder = NULL;
    jpeg_encode_engine_cfg_t engine = { .timeout_ms = 1000 };
    esp_err_t err = jpeg_new_encoder_engine(&engine, &encoder);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "JPEG encoder init failed: %s", esp_err_to_name(err));
        free(input);
        free(output);
        return false;
    }
    jpeg_encode_cfg_t config = {
        .height = DRAW_H,
        .width = DRAW_W,
        .src_type = JPEG_ENCODE_IN_FORMAT_RGB888,
        .sub_sample = JPEG_DOWN_SAMPLING_YUV422,
        .image_quality = 88,
        .pixel_reverse = false,
    };
    uint32_t encoded_size = 0;
    err = jpeg_encoder_process(encoder, &config, input, input_size, output, allocated_output,
                               &encoded_size);
    jpeg_del_encoder_engine(encoder);
    free(input);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "JPEG encode failed: %s", esp_err_to_name(err));
        free(output);
        return false;
    }

    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        free(output);
        return false;
    }
    bool ok = fwrite(output, 1, encoded_size, file) == encoded_size;
    if (fclose(file) != 0) {
        ok = false;
    }
    free(output);
    return ok;
}

static bool export_prompt_save(const char *text, void *user_data)
{
    (void)user_data;
    if (!save_jpeg_file(text)) {
        return false;
    }
    if (s_status != NULL) {
        ui_label_set_i18n(s_status, STR_DRAW_SAVED);
        lv_obj_set_style_text_color(s_status, lv_color_hex(theme_palette()->success),
                                    LV_PART_MAIN);
    }
    return true;
}

static void update_history_buttons(void)
{
    if (s_undo_button != NULL) {
        ui_button_set_enabled(s_undo_button, s_undo_count > 0);
    }
    if (s_redo_button != NULL) {
        ui_button_set_enabled(s_redo_button, s_redo_count > 0);
    }
}

static void update_swatch_ui(void)
{
    const theme_palette_t *theme = theme_palette();
    for (int i = 0; i < DRAW_PALETTE_COUNT; ++i) {
        lv_obj_t *button = s_swatch_buttons[i];
        if (button == NULL) {
            continue;
        }
        bool selected = s_palette[i] == s_color;
        lv_obj_set_style_border_width(button, selected ? 3 : 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(button, lv_color_hex(selected ? theme->text : theme->border),
                                      LV_PART_MAIN);
    }
}

static void update_layer_ui(void)
{
    const theme_palette_t *theme = theme_palette();
    for (int i = 0; i < DRAW_LAYERS; ++i) {
        lv_obj_t *name = s_layer_name_buttons[i];
        lv_obj_t *eye = s_layer_eye_buttons[i];
        if (name == NULL || eye == NULL) {
            continue;
        }
        bool active = i == s_active_layer;
        lv_obj_set_style_bg_color(name, lv_color_hex(active ? theme->accent : theme->panel_alt),
                                  LV_PART_MAIN);
        lv_obj_set_style_border_color(name, lv_color_hex(active ? theme->accent : theme->border),
                                      LV_PART_MAIN);
        lv_obj_t *name_label = ui_button_label(name);
        if (name_label != NULL) {
            lv_obj_set_style_text_color(name_label,
                                        lv_color_hex(active ? theme->on_accent : theme->text),
                                        LV_PART_MAIN);
        }
        lv_obj_t *eye_label = ui_button_label(eye);
        if (eye_label != NULL) {
            lv_label_set_text(eye_label,
                              s_layer_visible[i] ? LV_SYMBOL_EYE_OPEN : LV_SYMBOL_EYE_CLOSE);
            lv_obj_set_style_text_color(eye_label,
                                        lv_color_hex(s_layer_visible[i] ? theme->accent
                                                                        : theme->muted),
                                        LV_PART_MAIN);
        }
    }
}

static void update_tool_ui(void)
{
    if (s_tool_title != NULL) {
        ui_label_set_i18n(s_tool_title, s_tool_names[s_tool]);
    }
    if (s_filled_row != NULL) {
        lv_obj_set_hidden(s_filled_row, !(s_tool == TOOL_RECT || s_tool == TOOL_ELLIPSE));
    }
    if (s_selection_section != NULL) {
        lv_obj_set_hidden(s_selection_section, s_tool != TOOL_SELECT);
    }
    const theme_palette_t *theme = theme_palette();
    for (int i = 0; i < TOOL_COUNT; ++i) {
        lv_obj_t *button = s_tool_buttons[i];
        if (button == NULL) {
            continue;
        }
        bool active = i == (int)s_tool;
        lv_obj_set_style_bg_color(button, lv_color_hex(active ? theme->accent : theme->panel_alt),
                                  LV_PART_MAIN);
        lv_obj_set_style_border_color(button,
                                      lv_color_hex(active ? theme->accent : theme->border),
                                      LV_PART_MAIN);
        lv_obj_t *label = ui_button_label(button);
        if (label != NULL) {
            lv_obj_set_style_text_color(label,
                                        lv_color_hex(active ? theme->on_accent : theme->text),
                                        LV_PART_MAIN);
        }
    }
}

static void tool_clicked(lv_event_t *event)
{
    draw_tool_t tool = (draw_tool_t)(intptr_t)lv_event_get_user_data(event);
    if (tool >= TOOL_COUNT) {
        return;
    }
    if (s_tool == TOOL_SELECT && tool != TOOL_SELECT) {
        clear_selection();
    }
    s_tool = tool;
    update_tool_ui();
}

static void color_clicked(lv_event_t *event)
{
    int index = (int)(intptr_t)lv_event_get_user_data(event);
    if (index >= 0 && index < DRAW_PALETTE_COUNT) {
        s_color = s_palette[index];
        update_swatch_ui();
    }
}

static void size_changed(lv_event_t *event)
{
    (void)event;
    s_brush_size = (int)lv_slider_get_value(s_size_slider);
    char text[8];
    snprintf(text, sizeof(text), "%d", s_brush_size);
    ui_label_set_text(s_size_value, text);
}

static void filled_changed(lv_event_t *event)
{
    lv_obj_t *sw = (lv_obj_t *)lv_event_get_target(event);
    s_shape_filled = lv_obj_has_state(sw, LV_STATE_CHECKED);
}

static void layer_clicked(lv_event_t *event)
{
    int index = (int)(intptr_t)lv_event_get_user_data(event);
    if (index >= 0 && index < DRAW_LAYERS) {
        s_active_layer = index;
        update_layer_ui();
    }
}

static void layer_eye_clicked(lv_event_t *event)
{
    int index = (int)(intptr_t)lv_event_get_user_data(event);
    if (index < 0 || index >= DRAW_LAYERS) {
        return;
    }
    s_layer_visible[index] = !s_layer_visible[index];
    update_layer_ui();
    composite_all();
}

static void undo_clicked(lv_event_t *event)
{
    (void)event;
    history_undo();
}

static void redo_clicked(lv_event_t *event)
{
    (void)event;
    history_redo();
}

static void clear_layer_clicked(lv_event_t *event)
{
    (void)event;
    if (!history_push()) {
        return;
    }
    memset(s_layers[s_active_layer], 0, DRAW_PIXELS * sizeof(uint32_t));
    composite_all();
    update_history_buttons();
}

static void export_clicked(lv_event_t *event)
{
    (void)event;
    ui_prompt_open(STR_DRAW_JPEG_NAME, "drawing.jpg", export_prompt_save, NULL);
}

static void flip_h_clicked(lv_event_t *event)
{
    (void)event;
    selection_flip(true);
}

static void flip_v_clicked(lv_event_t *event)
{
    (void)event;
    selection_flip(false);
}

static void rotate_clicked(lv_event_t *event)
{
    (void)event;
    selection_rotate();
}

static void scale_up_clicked(lv_event_t *event)
{
    (void)event;
    selection_scale(2.0);
}

static void scale_down_clicked(lv_event_t *event)
{
    (void)event;
    selection_scale(0.5);
}

static void selection_delete_clicked(lv_event_t *event)
{
    (void)event;
    selection_delete();
}

static void deselect_clicked(lv_event_t *event)
{
    (void)event;
    clear_selection();
}

static void pointer_pressed(lv_event_t *event)
{
    int x, y;
    if (!s_engine_ready || !point_from_event(event, &x, &y)) {
        return;
    }
    s_pointer_down = true;
    s_last_x = x;
    s_last_y = y;
    s_press_x = x;
    s_press_y = y;

    switch (s_tool) {
    case TOOL_BRUSH:
    case TOOL_ERASER: {
        if (!history_push()) {
            s_pointer_down = false;
            return;
        }
        uint32_t color = s_tool == TOOL_ERASER ? 0 : s_color;
        stamp_brush(s_layers[s_active_layer], x, y, s_brush_size, color);
        int x0, y0, x1, y1;
        brush_bounds(x, y, s_brush_size, &x0, &y0, &x1, &y1);
        composite_region(x0, y0, x1, y1);
        break;
    }
    case TOOL_SELECT:
        clear_selection();
        s_selection_active = true;
        s_selection_start_x = x;
        s_selection_start_y = y;
        s_selection_x = x;
        s_selection_y = y;
        s_selection_w = 1;
        s_selection_h = 1;
        update_selection_overlay();
        break;
    case TOOL_LINE:
    case TOOL_RECT:
    case TOOL_ELLIPSE: {
        if (!history_push()) {
            s_pointer_down = false;
            return;
        }
        s_shape_base = history_top_pixels();
        s_shape_active = true;
        s_shape_prev_valid = false;
        history_restore_from(s_shape_base);
        draw_shape(s_layers[s_active_layer], x, y, x, y, s_color);
        int x0, y0, x1, y1;
        shape_bounds(x, y, x, y, &x0, &y0, &x1, &y1);
        composite_region(x0, y0, x1, y1);
        s_shape_prev_valid = true;
        s_shape_prev_x0 = x0;
        s_shape_prev_y0 = y0;
        s_shape_prev_x1 = x1;
        s_shape_prev_y1 = y1;
        break;
    }
    case TOOL_TEXT:
        s_pointer_down = false;
        s_text_x = x;
        s_text_y = y;
        ui_prompt_open(STR_DRAW_TEXT_PROMPT, "", text_prompt_save, NULL);
        break;
    default:
        s_pointer_down = false;
        break;
    }
}

static void pointer_pressing(lv_event_t *event)
{
    if (!s_pointer_down) {
        return;
    }
    int x, y;
    if (!point_from_event(event, &x, &y)) {
        return;
    }

    if (s_tool == TOOL_BRUSH || s_tool == TOOL_ERASER) {
        uint32_t color = s_tool == TOOL_ERASER ? 0 : s_color;
        brush_line(s_layers[s_active_layer], s_last_x, s_last_y, x, y, s_brush_size, color);
        int ax0, ay0, ax1, ay1, bx0, by0, bx1, by1;
        brush_bounds(s_last_x, s_last_y, s_brush_size, &ax0, &ay0, &ax1, &ay1);
        brush_bounds(x, y, s_brush_size, &bx0, &by0, &bx1, &by1);
        composite_region(ax0 < bx0 ? ax0 : bx0, ay0 < by0 ? ay0 : by0,
                         ax1 > bx1 ? ax1 : bx1, ay1 > by1 ? ay1 : by1);
        s_last_x = x;
        s_last_y = y;
    } else if (s_tool == TOOL_SELECT) {
        int x0 = s_selection_start_x < x ? s_selection_start_x : x;
        int y0 = s_selection_start_y < y ? s_selection_start_y : y;
        int x1 = s_selection_start_x > x ? s_selection_start_x : x;
        int y1 = s_selection_start_y > y ? s_selection_start_y : y;
        s_selection_x = x0;
        s_selection_y = y0;
        s_selection_w = x1 - x0 + 1;
        s_selection_h = y1 - y0 + 1;
        update_selection_overlay();
    } else if (s_shape_active && s_shape_base != NULL) {
        history_restore_from(s_shape_base);
        draw_shape(s_layers[s_active_layer], s_press_x, s_press_y, x, y, s_color);
        int x0, y0, x1, y1;
        shape_bounds(s_press_x, s_press_y, x, y, &x0, &y0, &x1, &y1);
        if (s_shape_prev_valid) {
            if (s_shape_prev_x0 < x0) x0 = s_shape_prev_x0;
            if (s_shape_prev_y0 < y0) y0 = s_shape_prev_y0;
            if (s_shape_prev_x1 > x1) x1 = s_shape_prev_x1;
            if (s_shape_prev_y1 > y1) y1 = s_shape_prev_y1;
        }
        composite_region(x0, y0, x1, y1);
        s_shape_prev_valid = true;
        s_shape_prev_x0 = x0;
        s_shape_prev_y0 = y0;
        s_shape_prev_x1 = x1;
        s_shape_prev_y1 = y1;
    }
}

static void pointer_released(lv_event_t *event)
{
    if (!s_pointer_down) {
        return;
    }
    int x, y;
    if (!point_from_event(event, &x, &y)) {
        x = s_last_x;
        y = s_last_y;
    }

    if (s_tool == TOOL_BRUSH || s_tool == TOOL_ERASER) {
        uint32_t color = s_tool == TOOL_ERASER ? 0 : s_color;
        brush_line(s_layers[s_active_layer], s_last_x, s_last_y, x, y, s_brush_size, color);
        int ax0, ay0, ax1, ay1, bx0, by0, bx1, by1;
        brush_bounds(s_last_x, s_last_y, s_brush_size, &ax0, &ay0, &ax1, &ay1);
        brush_bounds(x, y, s_brush_size, &bx0, &by0, &bx1, &by1);
        composite_region(ax0 < bx0 ? ax0 : bx0, ay0 < by0 ? ay0 : by0,
                         ax1 > bx1 ? ax1 : bx1, ay1 > by1 ? ay1 : by1);
    } else if (s_tool == TOOL_SELECT) {
        if (s_selection_w < 2 || s_selection_h < 2) {
            clear_selection();
        } else {
            update_selection_overlay();
        }
    } else if (s_shape_active && s_shape_base != NULL) {
        history_restore_from(s_shape_base);
        draw_shape(s_layers[s_active_layer], s_press_x, s_press_y, x, y, s_color);
        int x0, y0, x1, y1;
        shape_bounds(s_press_x, s_press_y, x, y, &x0, &y0, &x1, &y1);
        if (s_shape_prev_valid) {
            if (s_shape_prev_x0 < x0) x0 = s_shape_prev_x0;
            if (s_shape_prev_y0 < y0) y0 = s_shape_prev_y0;
            if (s_shape_prev_x1 > x1) x1 = s_shape_prev_x1;
            if (s_shape_prev_y1 > y1) y1 = s_shape_prev_y1;
        }
        composite_region(x0, y0, x1, y1);
        s_shape_prev_valid = false;
        s_shape_base = NULL;
        s_shape_active = false;
    }
    s_pointer_down = false;
}

static void pointer_lost(lv_event_t *event)
{
    pointer_released(event);
}

static lv_obj_t *make_section_title(lv_obj_t *parent, const char *text)
{
    return ui_label(parent, text, 14, theme_palette()->muted);
}

static lv_obj_t *make_toolbar(lv_obj_t *root)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *toolbar = lv_obj_create(root);
    lv_obj_remove_style_all(toolbar);
    lv_obj_set_width(toolbar, LV_PCT(100));
    lv_obj_set_height(toolbar, 40);
    lv_obj_set_scrollable(toolbar, false);
    lv_obj_set_flex_flow(toolbar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(toolbar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(toolbar, 8, LV_PART_MAIN);

    s_undo_button = ui_button_i18n(toolbar, STR_DRAW_UNDO, 96, 40, UI_BUTTON_SECONDARY,
                                   undo_clicked, NULL);
    s_redo_button = ui_button_i18n(toolbar, STR_DRAW_REDO, 96, 40, UI_BUTTON_SECONDARY,
                                   redo_clicked, NULL);
    ui_button_i18n(toolbar, STR_DRAW_CLEAR, 138, 40, UI_BUTTON_SECONDARY,
                   clear_layer_clicked, NULL);
    ui_button_i18n(toolbar, STR_DRAW_EXPORT, 142, 40, UI_BUTTON_PRIMARY, export_clicked, NULL);

    s_status = ui_label(toolbar, "", 14, theme->muted);
    lv_obj_set_flex_grow(s_status, 1);
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_DOT);
    return toolbar;
}

static lv_obj_t *make_tool_rail(lv_obj_t *main_row)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *rail = lv_obj_create(main_row);
    lv_obj_remove_style_all(rail);
    lv_obj_set_size(rail, 54, LV_PCT(100));
    lv_obj_set_style_bg_color(rail, lv_color_hex(theme->panel), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(rail, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(rail, lv_color_hex(theme->border), LV_PART_MAIN);
    lv_obj_set_style_border_width(rail, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(rail, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(rail, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_row(rail, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_column(rail, 0, LV_PART_MAIN);
    lv_obj_set_scrollable(rail, false);
    lv_obj_set_flex_flow(rail, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(rail, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (int i = 0; i < TOOL_COUNT; ++i) {
        s_tool_buttons[i] = ui_button(rail, s_tool_glyphs[i], 44, 42, UI_BUTTON_SECONDARY,
                                      tool_clicked, (void *)(intptr_t)i);
    }
    return rail;
}

static void create_options_panel(lv_obj_t *main_row)
{
    const theme_palette_t *theme = theme_palette();
    lv_obj_t *panel = lv_obj_create(main_row);
    lv_obj_remove_style_all(panel);
    lv_obj_set_size(panel, 270, LV_PCT(100));
    lv_obj_set_style_bg_color(panel, lv_color_hex(theme->panel), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(panel, lv_color_hex(theme->border), LV_PART_MAIN);
    lv_obj_set_style_border_width(panel, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(panel, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(panel, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_row(panel, 8, LV_PART_MAIN);
    lv_obj_set_scrollable(panel, true);
    lv_obj_set_scroll_dir(panel, LV_DIR_VER);
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_COLUMN);

    s_tool_title = ui_label(panel, "", 20, theme->text);
    make_section_title(panel, i18n(STR_DRAW_COLOR));

    lv_obj_t *swatches = lv_obj_create(panel);
    lv_obj_remove_style_all(swatches);
    lv_obj_set_width(swatches, LV_PCT(100));
    lv_obj_set_height(swatches, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(swatches, false);
    lv_obj_set_flex_flow(swatches, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(swatches, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_column(swatches, 6, LV_PART_MAIN);
    for (int i = 0; i < DRAW_PALETTE_COUNT; ++i) {
        lv_obj_t *swatch = lv_button_create(swatches);
        lv_obj_set_size(swatch, 30, 30);
        lv_obj_set_style_bg_color(swatch, lv_color_hex(s_palette[i]), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(swatch, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(swatch, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(swatch, lv_color_hex(theme->border), LV_PART_MAIN);
        lv_obj_set_style_shadow_width(swatch, 0, LV_PART_MAIN);
        lv_obj_set_style_radius(swatch, 7, LV_PART_MAIN);
        lv_obj_set_style_pad_all(swatch, 0, LV_PART_MAIN);
        lv_obj_add_event_cb(swatch, color_clicked, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_swatch_buttons[i] = swatch;
    }

    lv_obj_t *size_row = lv_obj_create(panel);
    lv_obj_remove_style_all(size_row);
    lv_obj_set_width(size_row, LV_PCT(100));
    lv_obj_set_height(size_row, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(size_row, false);
    lv_obj_set_flex_flow(size_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(size_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    make_section_title(size_row, i18n(STR_DRAW_SIZE));
    s_size_value = ui_label(size_row, "", 14, theme->text);

    s_size_slider = lv_slider_create(panel);
    ui_style_slider(s_size_slider);
    lv_obj_set_width(s_size_slider, LV_PCT(100));
    lv_obj_set_height(s_size_slider, 28);
    lv_obj_set_ext_click_area(s_size_slider, 16);
    lv_slider_set_range(s_size_slider, 1, 64);
    lv_slider_set_value(s_size_slider, s_brush_size, LV_ANIM_OFF);
    lv_obj_add_event_cb(s_size_slider, size_changed, LV_EVENT_VALUE_CHANGED, NULL);
    char size_text[8];
    snprintf(size_text, sizeof(size_text), "%d", s_brush_size);
    ui_label_set_text(s_size_value, size_text);

    s_filled_row = lv_obj_create(panel);
    lv_obj_remove_style_all(s_filled_row);
    lv_obj_set_width(s_filled_row, LV_PCT(100));
    lv_obj_set_height(s_filled_row, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(s_filled_row, false);
    lv_obj_set_flex_flow(s_filled_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_filled_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    make_section_title(s_filled_row, i18n(STR_DRAW_FILLED));
    lv_obj_t *filled_switch = lv_switch_create(s_filled_row);
    ui_style_switch(filled_switch);
    lv_obj_set_size(filled_switch, 58, 30);
    if (s_shape_filled) {
        lv_obj_add_state(filled_switch, LV_STATE_CHECKED);
    }
    lv_obj_add_event_cb(filled_switch, filled_changed, LV_EVENT_VALUE_CHANGED, NULL);

    s_selection_section = lv_obj_create(panel);
    lv_obj_remove_style_all(s_selection_section);
    lv_obj_set_width(s_selection_section, LV_PCT(100));
    lv_obj_set_height(s_selection_section, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(s_selection_section, false);
    lv_obj_set_flex_flow(s_selection_section, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_selection_section, 6, LV_PART_MAIN);
    make_section_title(s_selection_section, i18n(STR_DRAW_SELECTION));
    lv_obj_t *selection_buttons = lv_obj_create(s_selection_section);
    lv_obj_remove_style_all(selection_buttons);
    lv_obj_set_width(selection_buttons, LV_PCT(100));
    lv_obj_set_height(selection_buttons, LV_SIZE_CONTENT);
    lv_obj_set_scrollable(selection_buttons, false);
    lv_obj_set_flex_flow(selection_buttons, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_style_pad_row(selection_buttons, 6, LV_PART_MAIN);
    lv_obj_set_style_pad_column(selection_buttons, 6, LV_PART_MAIN);
    ui_button_i18n(selection_buttons, STR_DRAW_FLIP_H, 108, 36, UI_BUTTON_SECONDARY,
                   flip_h_clicked, NULL);
    ui_button_i18n(selection_buttons, STR_DRAW_FLIP_V, 108, 36, UI_BUTTON_SECONDARY,
                   flip_v_clicked, NULL);
    ui_button_i18n(selection_buttons, STR_DRAW_ROTATE, 108, 36, UI_BUTTON_SECONDARY,
                   rotate_clicked, NULL);
    ui_button_i18n(selection_buttons, STR_DRAW_SCALE_UP, 108, 36, UI_BUTTON_SECONDARY,
                   scale_up_clicked, NULL);
    ui_button_i18n(selection_buttons, STR_DRAW_SCALE_DOWN, 108, 36, UI_BUTTON_SECONDARY,
                   scale_down_clicked, NULL);
    ui_button_i18n(selection_buttons, STR_FILES_DELETE, 108, 36, UI_BUTTON_DANGER,
                   selection_delete_clicked, NULL);
    ui_button_i18n(selection_buttons, STR_DRAW_DESELECT, 108, 36, UI_BUTTON_SECONDARY,
                   deselect_clicked, NULL);

    make_section_title(panel, i18n(STR_DRAW_LAYERS));
    for (int i = 0; i < DRAW_LAYERS; ++i) {
        lv_obj_t *row = lv_obj_create(panel);
        lv_obj_remove_style_all(row);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, LV_SIZE_CONTENT);
        lv_obj_set_scrollable(row, false);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 6, LV_PART_MAIN);
        s_layer_eye_buttons[i] = ui_button_icon(row, LV_SYMBOL_EYE_OPEN, 30, 34,
                                                UI_BUTTON_GHOST, layer_eye_clicked,
                                                (void *)(intptr_t)i);
        s_layer_name_buttons[i] = ui_button_i18n(row, s_layer_names[i], 172, 34,
                                                 UI_BUTTON_SECONDARY, layer_clicked,
                                                 (void *)(intptr_t)i);
    }
}

lv_obj_t *app_draw_create(lv_obj_t *parent)
{
    const theme_palette_t *theme = theme_palette();
    ui_prompt_close();
    s_undo_button = NULL;
    s_redo_button = NULL;
    s_status = NULL;
    s_tool_title = NULL;
    s_selection_section = NULL;
    s_filled_row = NULL;
    s_size_slider = NULL;
    s_size_value = NULL;
    memset(s_tool_buttons, 0, sizeof(s_tool_buttons));
    memset(s_swatch_buttons, 0, sizeof(s_swatch_buttons));
    memset(s_layer_name_buttons, 0, sizeof(s_layer_name_buttons));
    memset(s_layer_eye_buttons, 0, sizeof(s_layer_eye_buttons));
    history_clear();
    s_image = NULL;
    s_selection_box = NULL;
    s_tool_buttons[0] = NULL;
    s_status = NULL;
    s_selection_active = false;
    s_pointer_down = false;
    s_shape_active = false;
    s_shape_base = NULL;

    lv_obj_t *root = lv_obj_create(parent);
    ui_apply_screen(root);
    lv_obj_set_size(root, LV_PCT(100), LV_PCT(100));
    lv_obj_set_scrollable(root, false);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(root, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_row(root, 8, LV_PART_MAIN);

    if (!engine_ensure()) {
        lv_obj_t *error = ui_label(root, "Not enough memory for the drawing canvas.",
                                   20, theme->danger);
        lv_obj_center(error);
        return root;
    }

    composite_all();
    make_toolbar(root);

    lv_obj_t *main_row = lv_obj_create(root);
    lv_obj_remove_style_all(main_row);
    lv_obj_set_width(main_row, LV_PCT(100));
    lv_obj_set_flex_grow(main_row, 1);
    lv_obj_set_scrollable(main_row, false);
    lv_obj_set_flex_flow(main_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(main_row, 8, LV_PART_MAIN);

    make_tool_rail(main_row);

    lv_obj_t *canvas_area = lv_obj_create(main_row);
    lv_obj_remove_style_all(canvas_area);
    lv_obj_set_flex_grow(canvas_area, 1);
    lv_obj_set_height(canvas_area, LV_PCT(100));
    lv_obj_set_scrollable(canvas_area, false);
    lv_obj_set_style_bg_color(canvas_area, lv_color_hex(theme->panel_alt), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(canvas_area, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(canvas_area, lv_color_hex(theme->border), LV_PART_MAIN);
    lv_obj_set_style_border_width(canvas_area, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(canvas_area, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(canvas_area, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(canvas_area, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(canvas_area, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    s_image = lv_image_create(canvas_area);
    lv_image_set_src(s_image, &s_image_dsc);
    lv_obj_set_size(s_image, DRAW_W, DRAW_H);
    lv_obj_set_scrollable(s_image, false);
    lv_obj_set_clickable(s_image, true);
    lv_obj_add_event_cb(s_image, pointer_pressed, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_image, pointer_pressing, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_image, pointer_released, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_image, pointer_lost, LV_EVENT_PRESS_LOST, NULL);

    s_selection_box = lv_obj_create(s_image);
    lv_obj_remove_style_all(s_selection_box);
    lv_obj_set_clickable(s_selection_box, false);
    lv_obj_set_scrollable(s_selection_box, false);
    lv_obj_set_style_bg_opa(s_selection_box, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_selection_box, lv_color_hex(theme->accent), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_selection_box, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(s_selection_box, 0, LV_PART_MAIN);
    lv_obj_set_hidden(s_selection_box, true);

    create_options_panel(main_row);

    update_swatch_ui();
    update_tool_ui();
    update_layer_ui();
    update_history_buttons();
    update_selection_overlay();
    composite_all();
    return root;
}

void app_draw_close(void)
{
    s_undo_button = NULL;
    s_redo_button = NULL;
    s_status = NULL;
    s_tool_title = NULL;
    s_selection_section = NULL;
    s_filled_row = NULL;
    s_size_slider = NULL;
    s_size_value = NULL;
    memset(s_tool_buttons, 0, sizeof(s_tool_buttons));
    memset(s_swatch_buttons, 0, sizeof(s_swatch_buttons));
    memset(s_layer_name_buttons, 0, sizeof(s_layer_name_buttons));
    memset(s_layer_eye_buttons, 0, sizeof(s_layer_eye_buttons));
    history_clear();
    s_pointer_down = false;
    s_shape_active = false;
    s_shape_base = NULL;
    s_selection_active = false;
    s_image = NULL;
    s_selection_box = NULL;
    ui_prompt_close();
}
