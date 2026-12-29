#include "print_raster.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_log.h"
#include "font8x8_basic.h"

#define TAG "print_raster"

#define PWG_PAGE_HEADER_LENGTH 1796u
#define PWG_PAGE_HEADER_TOTAL (4u + PWG_PAGE_HEADER_LENGTH)
#define RASTER_MAX_COLUMNS 90u
#define RASTER_LINES_PER_PAGE 52u
#define RASTER_LINE_SPACING_PT 14u
#define RASTER_PAGE_MARGIN_PT 40u
#define RASTER_MIN_COLUMNS 20u

typedef struct {
    uint8_t *data;
    size_t length;
    size_t capacity;
    size_t limit;
} raster_buffer_t;

typedef struct {
    const char *name;
    uint32_t width_pt;
    uint32_t height_pt;
    uint32_t width_300;
    uint32_t height_300;
} raster_media_t;

/* Dimensions at 300 dpi are the exact integer raster sizes for each media. */
static const raster_media_t s_media[] = {
    { "iso_a4_210x297mm", 595, 842, 2480, 3508 },
    { "na_letter_8.5x11in", 612, 792, 2550, 3300 },
    { "na_legal_8.5x14in", 612, 1008, 2550, 4200 },
    { "iso_a5_148x210mm", 420, 595, 1748, 2480 },
    { "na_executive_7.25x10.5in", 522, 756, 2175, 3150 },
};

typedef struct {
    raster_buffer_t output;
    raster_buffer_t white_line;
    uint8_t *cell;
    size_t cell_size;
    const raster_media_t *media;
    uint32_t dpi;
    uint32_t width_pt;
    uint32_t height_pt;
    uint32_t width_px;
    uint32_t height_px;
    uint32_t margin_x;
    uint32_t margin_y;
    uint32_t scale;
    uint32_t char_width;
    uint32_t line_height;
    uint32_t columns;
    uint32_t lines_per_page;
    uint32_t row_bytes;
    uint32_t unit_size;
    uint32_t bits_per_pixel;
    uint32_t color_space;
    uint32_t num_colors;
    uint32_t alternate_primary;
    bool color;
    bool page_open;
    bool any_page;
    uint32_t lines_on_page;
    uint32_t y_cursor;
} raster_context_t;

static bool buffer_reserve(raster_buffer_t *buffer, size_t extra)
{
    if (buffer->limit != 0 &&
        (extra > buffer->limit || buffer->length > buffer->limit - extra)) {
        return false;
    }
    if (extra > SIZE_MAX - buffer->length) {
        return false;
    }
    size_t needed = buffer->length + extra;
    if (needed <= buffer->capacity) {
        return true;
    }
    size_t capacity = buffer->capacity != 0 ? buffer->capacity : 1024;
    while (capacity < needed) {
        if (capacity > SIZE_MAX / 2) {
            capacity = needed;
            break;
        }
        capacity *= 2;
    }
    uint8_t *data = (uint8_t *)realloc(buffer->data, capacity);
    if (data == NULL) {
        return false;
    }
    buffer->data = data;
    buffer->capacity = capacity;
    return true;
}

static bool buffer_append(raster_buffer_t *buffer, const void *data, size_t length)
{
    if (!buffer_reserve(buffer, length)) {
        return false;
    }
    if (length > 0) {
        memcpy(buffer->data + buffer->length, data, length);
    }
    buffer->length += length;
    return true;
}

static bool buffer_append_byte(raster_buffer_t *buffer, uint8_t value)
{
    return buffer_append(buffer, &value, 1);
}

static void write_u32(uint8_t *target, uint32_t value)
{
    target[0] = (uint8_t)(value >> 24);
    target[1] = (uint8_t)(value >> 16);
    target[2] = (uint8_t)(value >> 8);
    target[3] = (uint8_t)value;
}

static void write_cstring(uint8_t *target, size_t field_length, const char *text)
{
    memset(target, 0, field_length);
    if (text == NULL) {
        return;
    }
    size_t length = strlen(text);
    if (length > field_length - 1) {
        length = field_length - 1;
    }
    memcpy(target, text, length);
}

/*
 * PackBits-style run-length encoding of one raster line.  Each "unit" is one
 * pixel for 8-bit grayscale or three bytes for 24-bit sRGB, matching the
 * PWG Raster page bitmap rules.
 */
static bool packbits_line(raster_buffer_t *out, const uint8_t *units, size_t count,
                          size_t unit_size)
{
    size_t index = 0;
    while (index < count) {
        size_t run = 1;
        while (index + run < count && run < 128 &&
               memcmp(units + index * unit_size, units + (index + run) * unit_size,
                      unit_size) == 0) {
            run++;
        }
        if (run >= 2) {
            if (!buffer_append_byte(out, (uint8_t)(run - 1)) ||
                !buffer_append(out, units + index * unit_size, unit_size)) {
                return false;
            }
            index += run;
            continue;
        }

        size_t literals = 1;
        while (index + literals < count && literals < 128) {
            if (index + literals + 1 < count &&
                memcmp(units + (index + literals) * unit_size,
                       units + (index + literals + 1) * unit_size, unit_size) == 0) {
                break;
            }
            literals++;
        }
        if (literals >= 2) {
            if (!buffer_append_byte(out, (uint8_t)(257 - literals)) ||
                !buffer_append(out, units + index * unit_size, literals * unit_size)) {
                return false;
            }
            index += literals;
        } else {
            if (!buffer_append_byte(out, 0) ||
                !buffer_append(out, units + index * unit_size, unit_size)) {
                return false;
            }
            index++;
        }
    }
    return true;
}

static bool write_page_header(raster_context_t *ctx)
{
    uint8_t page[PWG_PAGE_HEADER_TOTAL];
    memset(page, 0, sizeof(page));
    memcpy(page, "RaS2", 4);
    uint8_t *header = page + 4;

    write_cstring(header + 0, 64, "PwgRaster");
    write_cstring(header + 192, 64, "Automatic");
    write_u32(header + 268, 0); /* CutMedia */
    write_u32(header + 272, 0); /* Duplex */
    write_u32(header + 276, ctx->dpi);
    write_u32(header + 280, ctx->dpi);
    write_u32(header + 340, 1); /* NumCopies */
    write_u32(header + 344, 0); /* Orientation */
    write_u32(header + 352, ctx->width_pt);
    write_u32(header + 356, ctx->height_pt);
    write_u32(header + 372, ctx->width_px);
    write_u32(header + 376, ctx->height_px);
    write_u32(header + 384, 8); /* BitsPerColor */
    write_u32(header + 388, ctx->bits_per_pixel);
    write_u32(header + 392, ctx->row_bytes);
    write_u32(header + 396, 0); /* ColorOrder: chunky */
    write_u32(header + 400, ctx->color_space);
    write_u32(header + 420, ctx->num_colors);
    write_u32(header + 452, 0); /* TotalPageCount unknown */
    write_u32(header + 456, 1); /* CrossFeedTransform */
    write_u32(header + 460, 1); /* FeedTransform */
    write_u32(header + 480, ctx->alternate_primary);
    write_u32(header + 484, 0); /* PrintQuality default */
    write_u32(header + 508, 0); /* VendorIdentifier */
    write_u32(header + 512, 0); /* VendorLength */
    write_cstring(header + 1668, 64, "");
    write_cstring(header + 1732, 64, ctx->media->name);
    return buffer_append(&ctx->output, page, sizeof(page));
}

static bool emit_white_rows(raster_context_t *ctx, uint32_t rows)
{
    uint32_t total = rows;
    while (rows > 0) {
        uint32_t chunk = rows > 256 ? 256 : rows;
        if (!buffer_append_byte(&ctx->output, (uint8_t)(chunk - 1)) ||
            !buffer_append(&ctx->output, ctx->white_line.data, ctx->white_line.length)) {
            return false;
        }
        rows -= chunk;
    }
    ctx->y_cursor += total;
    return true;
}

static bool open_page(raster_context_t *ctx)
{
    if (!write_page_header(ctx)) {
        return false;
    }
    ctx->page_open = true;
    ctx->any_page = true;
    ctx->lines_on_page = 0;
    ctx->y_cursor = 0;
    return true;
}

static bool close_page(raster_context_t *ctx)
{
    if (!ctx->page_open) {
        return true;
    }
    if (ctx->y_cursor > ctx->height_px) {
        return false;
    }
    if (!emit_white_rows(ctx, ctx->height_px - ctx->y_cursor)) {
        return false;
    }
    ctx->page_open = false;
    return true;
}

static bool emit_text_line(raster_context_t *ctx, const char *line, size_t length)
{
    if (!ctx->page_open && !open_page(ctx)) {
        return false;
    }
    if (ctx->lines_on_page >= ctx->lines_per_page) {
        if (!close_page(ctx) || !open_page(ctx)) {
            return false;
        }
    }

    uint32_t top = ctx->margin_y + ctx->lines_on_page * ctx->line_height;
    if (top < ctx->y_cursor) {
        return false;
    }
    if (!emit_white_rows(ctx, top - ctx->y_cursor)) {
        return false;
    }

    memset(ctx->cell, 0xFF, ctx->cell_size);
    size_t count = length > ctx->columns ? (size_t)ctx->columns : length;
    for (size_t character = 0; character < count; ++character) {
        unsigned char glyph = (unsigned char)line[character];
        if (glyph < 32 || glyph > 126) {
            continue;
        }
        uint32_t glyph_x = ctx->margin_x + (uint32_t)character * ctx->char_width;
        for (uint32_t row = 0; row < 8; ++row) {
            uint8_t bits = font8x8_basic[glyph][row];
            if (bits == 0) {
                continue;
            }
            for (uint32_t column = 0; column < 8; ++column) {
                if ((bits & (1u << column)) == 0) {
                    continue;
                }
                uint32_t pixel_x = glyph_x + column * ctx->scale;
                for (uint32_t sy = 0; sy < ctx->scale; ++sy) {
                    uint8_t *scanline =
                        ctx->cell + ((row * ctx->scale + sy) * ctx->row_bytes);
                    if (ctx->color) {
                        for (uint32_t sx = 0; sx < ctx->scale; ++sx) {
                            uint8_t *pixel = scanline + (pixel_x + sx) * 3u;
                            pixel[0] = 0;
                            pixel[1] = 0;
                            pixel[2] = 0;
                        }
                    } else {
                        memset(scanline + pixel_x, 0, ctx->scale);
                    }
                }
            }
        }
    }

    uint32_t cell_height = 8u * ctx->scale;
    for (uint32_t row = 0; row < cell_height; ++row) {
        if (!buffer_append_byte(&ctx->output, 0) ||
            !packbits_line(&ctx->output, ctx->cell + row * ctx->row_bytes, ctx->width_px,
                           ctx->unit_size)) {
            return false;
        }
    }
    ctx->y_cursor += cell_height;
    ctx->lines_on_page++;
    return true;
}

static const raster_media_t *select_media(const char *name)
{
    if (name != NULL && name[0] != '\0') {
        for (size_t index = 0; index < sizeof(s_media) / sizeof(s_media[0]); ++index) {
            if (strcasecmp(name, s_media[index].name) == 0) {
                return &s_media[index];
            }
        }
    }
    return &s_media[0]; /* A4 */
}

bool print_raster_text(const char *text, size_t text_length, const char *media,
                       const print_raster_caps_t *caps, size_t max_output,
                       uint8_t **output, size_t *output_length)
{
    if (text == NULL || caps == NULL || output == NULL || output_length == NULL) {
        return false;
    }
    if (!caps->sgray8 && !caps->srgb8) {
        return false;
    }

    raster_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.output.limit = max_output;
    ctx.media = select_media(media);
    ctx.dpi = caps->resolution;
    if (ctx.dpi < 150 || ctx.dpi > 1200) {
        ctx.dpi = 300;
    }
    ctx.color = !caps->sgray8;
    ctx.width_pt = ctx.media->width_pt;
    ctx.height_pt = ctx.media->height_pt;
    ctx.width_px = ctx.media->width_300 * ctx.dpi / 300u;
    ctx.height_px = ctx.media->height_300 * ctx.dpi / 300u;
    ctx.scale = (ctx.dpi + 37u) / 75u;
    if (ctx.scale < 2) {
        ctx.scale = 2;
    }
    ctx.char_width = 8u * ctx.scale;
    ctx.margin_x = (RASTER_PAGE_MARGIN_PT * ctx.dpi + 36u) / 72u;
    ctx.margin_y = ctx.margin_x;
    ctx.line_height = (RASTER_LINE_SPACING_PT * ctx.dpi + 36u) / 72u;
    if (ctx.width_px <= ctx.margin_x * 2 || ctx.char_width == 0) {
        return false;
    }
    ctx.columns = (ctx.width_px - ctx.margin_x * 2) / ctx.char_width;
    if (ctx.columns > RASTER_MAX_COLUMNS) {
        ctx.columns = RASTER_MAX_COLUMNS;
    }
    if (ctx.columns < RASTER_MIN_COLUMNS) {
        return false;
    }
    uint32_t cell_height = 8u * ctx.scale;
    if (ctx.height_px <= ctx.margin_y + cell_height) {
        return false;
    }
    ctx.lines_per_page =
        (ctx.height_px - ctx.margin_y - cell_height) / ctx.line_height + 1;
    if (ctx.lines_per_page > RASTER_LINES_PER_PAGE) {
        ctx.lines_per_page = RASTER_LINES_PER_PAGE;
    }
    if (ctx.lines_per_page < 1) {
        return false;
    }
    ctx.unit_size = ctx.color ? 3u : 1u;
    ctx.row_bytes = ctx.width_px * ctx.unit_size;
    ctx.bits_per_pixel = ctx.color ? 24u : 8u;
    ctx.color_space = ctx.color ? 19u : 18u;
    ctx.num_colors = ctx.color ? 3u : 1u;
    ctx.alternate_primary = ctx.color ? 0x00ffffffu : 0u;

    ctx.cell_size = (size_t)ctx.row_bytes * cell_height;
    ctx.cell = (uint8_t *)malloc(ctx.cell_size);
    uint8_t *white = (uint8_t *)malloc(ctx.row_bytes);
    bool ok = ctx.cell != NULL && white != NULL;
    if (ok) {
        memset(white, 0xFF, ctx.row_bytes);
        ok = packbits_line(&ctx.white_line, white, ctx.width_px, ctx.unit_size);
    }
    free(white);
    if (!ok) {
        free(ctx.output.data);
        free(ctx.white_line.data);
        free(ctx.cell);
        return false;
    }

    char line[RASTER_MAX_COLUMNS + 1];
    size_t line_length = 0;
    bool line_emitted = false;
    for (size_t index = 0; index < text_length && ok; ++index) {
        unsigned char character = (unsigned char)text[index];
        if (character == '\r') {
            continue;
        }
        if (character == '\n' || character == '\f') {
            if (line_length > 0 || !line_emitted) {
                ok = emit_text_line(&ctx, line, line_length);
                if (!ok) {
                    break;
                }
            }
            line_length = 0;
            line_emitted = false;
            if (character == '\f') {
                ok = close_page(&ctx);
            }
            continue;
        }
        char printable = (character >= 32 && character <= 126) ? (char)character : '?';
        int repeat = character == '\t' ? 4 : 1;
        for (int step = 0; step < repeat && ok; ++step) {
            if (line_length >= ctx.columns) {
                ok = emit_text_line(&ctx, line, line_length);
                if (!ok) {
                    break;
                }
                line_length = 0;
                line_emitted = true;
            }
            line[line_length++] = character == '\t' ? ' ' : printable;
        }
    }
    if (ok && line_length > 0) {
        ok = emit_text_line(&ctx, line, line_length);
    }
    if (ok) {
        if (!ctx.any_page) {
            ok = open_page(&ctx);
        }
        if (ok) {
            ok = close_page(&ctx);
        }
    }
    if (ok) {
        *output = ctx.output.data;
        *output_length = ctx.output.length;
        ESP_LOGI(TAG, "Built %u-byte PWG Raster (%s, %ux%u, %u dpi)", (unsigned)ctx.output.length,
                 ctx.color ? "srgb_8" : "sgray_8", (unsigned)ctx.width_px,
                 (unsigned)ctx.height_px, (unsigned)ctx.dpi);
    } else {
        free(ctx.output.data);
        *output = NULL;
        *output_length = 0;
    }
    free(ctx.white_line.data);
    free(ctx.cell);
    return ok;
}
