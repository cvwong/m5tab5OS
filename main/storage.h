#pragma once

#include <stdbool.h>

#define STORAGE_SD_ROOT "/sdcard"
#define STORAGE_USB_ROOT "/usb"

/** Mount available storage volumes. Safe to call once during startup. */
void storage_init(void);

bool storage_sd_mounted(void);
bool storage_usb_mounted(void);

/** True if either storage volume is available. */
bool storage_any_mounted(void);
