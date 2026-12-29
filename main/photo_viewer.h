#pragma once

#include <stdbool.h>

/** Open the photo list over the current screen. */
bool photo_viewer_open(const char *directory);
void photo_viewer_close(void);
bool photo_viewer_is_open(void);
