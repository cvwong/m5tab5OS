#include "notes_storage.h"

#include <stdio.h>
#include <string.h>

#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "esp_spiffs.h"
#include "sdkconfig.h"

#define TAG "notes_storage"
#define NOTES_FILE_PATH CONFIG_BSP_SPIFFS_MOUNT_POINT "/notes.dat"
#define NOTES_TEMP_PATH CONFIG_BSP_SPIFFS_MOUNT_POINT "/notes.tmp"
#define NOTES_FILE_VERSION 1u

static bool s_ready;
static bool s_format_tried;

esp_err_t notes_storage_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }

    esp_err_t err = bsp_spiffs_mount();
    if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
        s_ready = true;
        return ESP_OK;
    }

    if (!s_format_tried) {
        s_format_tried = true;
        ESP_LOGW(TAG, "Mounting notes storage failed (%s); formatting it once",
                 esp_err_to_name(err));
        esp_err_t format_err = esp_spiffs_format(CONFIG_BSP_SPIFFS_PARTITION_LABEL);
        if (format_err != ESP_OK) {
            ESP_LOGE(TAG, "Formatting notes storage failed: %s",
                     esp_err_to_name(format_err));
            return format_err;
        }
        err = bsp_spiffs_mount();
        if (err == ESP_OK || err == ESP_ERR_INVALID_STATE) {
            s_ready = true;
            return ESP_OK;
        }
    }

    ESP_LOGE(TAG, "Could not mount notes storage: %s", esp_err_to_name(err));
    return err;
}

bool notes_storage_load(sticky_note_t *notes, size_t *count)
{
    if (notes == NULL || count == NULL) {
        return false;
    }
    *count = 0;
    if (notes_storage_init() != ESP_OK) {
        return false;
    }

    FILE *file = fopen(NOTES_FILE_PATH, "rb");
    if (file == NULL) {
        return true;
    }

    char magic[4] = {0};
    uint16_t version = 0;
    uint16_t file_count = 0;
    if (fread(magic, 1, sizeof(magic), file) != sizeof(magic) ||
        memcmp(magic, "SNOT", sizeof(magic)) != 0 ||
        fread(&version, sizeof(version), 1, file) != 1 ||
        version != NOTES_FILE_VERSION ||
        fread(&file_count, sizeof(file_count), 1, file) != 1) {
        fclose(file);
        ESP_LOGW(TAG, "Ignoring invalid notes file");
        return false;
    }

    size_t read_count = file_count;
    if (read_count > NOTES_MAX) {
        read_count = NOTES_MAX;
    }

    for (size_t i = 0; i < read_count; ++i) {
        uint16_t length = 0;
        if (fread(&length, sizeof(length), 1, file) != 1 ||
            length == 0 || length >= NOTES_MAX_TEXT_BYTES ||
            fread(notes[i].text, 1, length, file) != length ||
            fread(&notes[i].color, sizeof(notes[i].color), 1, file) != 1 ||
            fread(&notes[i].timestamp, sizeof(notes[i].timestamp), 1, file) != 1) {
            fclose(file);
            ESP_LOGW(TAG, "Ignoring truncated notes file");
            return false;
        }
        notes[i].text[length] = '\0';
        if (notes[i].color >= NOTES_COLOR_COUNT) {
            notes[i].color = 0;
        }
    }

    fclose(file);
    *count = read_count;
    return true;
}

bool notes_storage_save(const sticky_note_t *notes, size_t count)
{
    if (notes == NULL || count > NOTES_MAX) {
        return false;
    }
    if (notes_storage_init() != ESP_OK) {
        return false;
    }

    FILE *file = fopen(NOTES_TEMP_PATH, "wb");
    if (file == NULL) {
        ESP_LOGW(TAG, "Could not open the temporary notes file");
        return false;
    }

    const char magic[4] = {'S', 'N', 'O', 'T'};
    const uint16_t version = NOTES_FILE_VERSION;
    const uint16_t file_count = (uint16_t)count;
    bool ok = fwrite(magic, 1, sizeof(magic), file) == sizeof(magic) &&
              fwrite(&version, sizeof(version), 1, file) == 1 &&
              fwrite(&file_count, sizeof(file_count), 1, file) == 1;

    for (size_t i = 0; ok && i < count; ++i) {
        size_t length = strlen(notes[i].text);
        if (length >= NOTES_MAX_TEXT_BYTES) {
            length = NOTES_MAX_TEXT_BYTES - 1;
        }
        const uint16_t stored_length = (uint16_t)length;
        ok = fwrite(&stored_length, sizeof(stored_length), 1, file) == 1 &&
             fwrite(notes[i].text, 1, length, file) == length &&
             fwrite(&notes[i].color, sizeof(notes[i].color), 1, file) == 1 &&
             fwrite(&notes[i].timestamp, sizeof(notes[i].timestamp), 1, file) == 1;
    }

    if (fclose(file) != 0) {
        ok = false;
    }
    if (!ok) {
        remove(NOTES_TEMP_PATH);
        ESP_LOGE(TAG, "Could not write the notes file");
        return false;
    }

    (void)remove(NOTES_FILE_PATH);
    if (rename(NOTES_TEMP_PATH, NOTES_FILE_PATH) != 0) {
        remove(NOTES_TEMP_PATH);
        ESP_LOGE(TAG, "Could not replace the notes file");
        return false;
    }
    return true;
}
