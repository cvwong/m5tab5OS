#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* PWG Raster capabilities reported by the printer. */
typedef struct {
    bool sgray8;
    bool srgb8;
    uint32_t resolution;
} print_raster_caps_t;

/*
 * Build a PWG Raster document from plain ASCII text for printers that do not
 * accept PDF.  The page uses the printer's default media when it is one of
 * the sizes this module knows about, otherwise A4.  At most max_output bytes
 * are produced.  On success the caller owns *output and must free() it.
 */
bool print_raster_text(const char *text, size_t text_length, const char *media,
                       const print_raster_caps_t *caps, size_t max_output,
                       uint8_t **output, size_t *output_length);
