#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "storage.h"

#define CAMERA_PREVIEW_WIDTH 1280
#define CAMERA_PREVIEW_HEIGHT 656
#define CAMERA_SENSOR_WIDTH 1600
#define CAMERA_SENSOR_HEIGHT 1200
#define CAMERA_PHOTO_WIDTH 1600
#define CAMERA_PHOTO_HEIGHT 1200
#define CAMERA_PHOTO_DIR STORAGE_SD_ROOT "/Photos"

typedef enum {
    CAMERA_SERVICE_STATE_IDLE = 0,
    CAMERA_SERVICE_STATE_STARTING,
    CAMERA_SERVICE_STATE_RUNNING,
    CAMERA_SERVICE_STATE_FAILED,
} camera_service_state_t;

/** Start the capture task. The camera itself is initialized in the background. */
esp_err_t camera_service_start(void);

/** Stop the capture task and release every camera buffer. */
void camera_service_stop(void);

camera_service_state_t camera_service_state(void);

/** Rotate preview and stills by 180 degrees to match the interface. */
void camera_service_set_orientation_flipped(bool flipped);

/**
 * Claim the newest preview frame. The caller must hand the buffer to LVGL as
 * the canvas buffer and then call camera_service_preview_commit().
 */
bool camera_service_preview_acquire(const uint8_t **pixels, uint32_t *sequence);
void camera_service_preview_commit(void);

/**
 * Pause or resume per-frame preview scaling. The capture task keeps draining
 * the V4L2 queue, but skips the PPA work while paused so another screen (for
 * example the photo viewer) gets the CPU and memory bandwidth.
 */
void camera_service_set_preview_paused(bool paused);

/** Queue a full-resolution JPEG capture. Returns false when busy or not running. */
bool camera_service_capture(void);
bool camera_service_capture_busy(void);

/**
 * Retrieve a completed capture result once. `name` receives the file name
 * (not the full path).
 */
bool camera_service_take_capture_result(bool *ok, char *name, size_t name_size);
