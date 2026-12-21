#pragma once

#include <stddef.h>
#include <stdint.h>

#include "app.h"

const app_descriptor_t *app_registry_all(size_t *count);
const app_descriptor_t *app_registry_find(const char *id);
const app_descriptor_t *app_registry_home(void);
uint32_t app_registry_default_shortcuts(void);
