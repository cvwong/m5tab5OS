#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    PRINT_STATE_IDLE = 0,
    PRINT_STATE_BUSY,
    PRINT_STATE_SUCCESS,
    PRINT_STATE_ERROR,
} print_state_t;

bool print_service_init(void);
bool print_service_validate_address(const char *address);
bool print_service_print_network(const char *address, const char *file_path, bool test_page);
bool print_service_print_usb(const char *file_path, bool test_page);

print_state_t print_service_state(void);
bool print_service_is_busy(void);
void print_service_get_status(char *buffer, size_t capacity);
