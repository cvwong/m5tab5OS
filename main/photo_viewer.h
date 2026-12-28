#pragma once

#include <stdbool.h>

/** Open the photo viewer over the current screen. */
bool photo_viewer_open(const char *directory);
void photo_viewer_close(void);
bool photo_viewer_is_open(void);
