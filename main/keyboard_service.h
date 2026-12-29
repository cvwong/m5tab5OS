#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define KEYBOARD_EVENT_TEXT_SIZE 16
#define KEYBOARD_MODIFIER_CTRL 0x01
#define KEYBOARD_MODIFIER_ALT 0x04

typedef struct {
    uint8_t modifier;
    char text[KEYBOARD_EVENT_TEXT_SIZE];
} keyboard_event_t;

/**
 * @brief Start the optional M5Stack Keyboard for Tab5 service.
 *
 * The keyboard plugs into Ext.Port1 and is an I2C device at address 0x6D.
 * The service probes for it in the background, so it may be connected after
 * boot.  Key reports are queued for the UI task.
 */
esp_err_t keyboard_service_start(void);

/** Take one queued key event without blocking. */
bool keyboard_service_take_event(keyboard_event_t *event);

/** Whether the physical keyboard is currently detected. */
bool keyboard_service_connected(void);
