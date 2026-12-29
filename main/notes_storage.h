#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define NOTES_MAX 12
#define NOTES_COLOR_COUNT 6
#define NOTES_MAX_TEXT_CHARS 256
#define NOTES_MAX_TEXT_BYTES (NOTES_MAX_TEXT_CHARS * 4 + 1)

typedef struct {
    char text[NOTES_MAX_TEXT_BYTES];
    uint8_t color;
    int64_t timestamp;
} sticky_note_t;

/**
 * @brief Mount the SPIFFS partition used for sticky notes.
 *
 * The partition is formatted once if it has never been mounted before.
 */
esp_err_t notes_storage_init(void);

/** Load notes from SPIFFS. *count is set to 0 when the file does not exist. */
bool notes_storage_load(sticky_note_t *notes, size_t *count);

/** Save all notes to SPIFFS using a temporary file and rename. */
bool notes_storage_save(const sticky_note_t *notes, size_t count);
