#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool usb_printer_init(void);
bool usb_printer_is_ready(void);
void usb_printer_get_status(char *buffer, size_t capacity);

/**
 * @brief Send one HTTP/IPP request through an IPP-over-USB printer.
 *
 * @param request Complete IPP request body (the HTTP header is added here).
 * @param response Receives the IPP response body.
 */
bool usb_printer_post(const uint8_t *request, size_t request_length, uint8_t *response,
                      size_t response_capacity, size_t *response_length, int *http_status);
