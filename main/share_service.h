#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/**
 * @brief Start the browser-based file sharing server on port 80.
 *
 * Requires Wi-Fi STA connectivity and a mounted TF card. A random password is
 * generated for each start and is shown in the Share app.
 */
esp_err_t share_service_start(void);
void share_service_stop(void);
bool share_service_is_running(void);

/** Username and current random password for HTTP Basic Auth (empty if stopped). */
const char *share_service_username(void);
const char *share_service_password(void);

#define SHARE_SERVICE_UPLOAD_NAME_MAX 96

/**
 * @brief Consume pending upload-completion events.
 *
 * Returns true after one or more uploads complete and copies the most recent
 * file name plus the number of uploads since the previous call.
 */
bool share_service_take_upload(char *name, size_t name_size, uint32_t *count);
