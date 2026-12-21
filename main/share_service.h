#pragma once

#include <stdbool.h>

#include "esp_err.h"

/**
 * @brief Start the browser-based file sharing server on port 80.
 *
 * Requires Wi-Fi STA connectivity and a mounted TF card.
 */
esp_err_t share_service_start(void);
void share_service_stop(void);
bool share_service_is_running(void);
