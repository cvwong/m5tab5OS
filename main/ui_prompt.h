#pragma once

#include <stdbool.h>

#include "i18n.h"
#include "lvgl.h"

typedef bool (*ui_prompt_save_cb_t)(const char *text, void *user_data);

/**
 * @brief Show a modal one-line text prompt with an on-screen keyboard.
 *
 * The callback runs from the LVGL task. Returning true closes the prompt;
 * returning false leaves it open and displays an error message.
 */
void ui_prompt_open(i18n_str_t title, const char *initial, ui_prompt_save_cb_t save_cb,
                    void *user_data);
void ui_prompt_open_password(i18n_str_t title, const char *initial,
                             ui_prompt_save_cb_t save_cb, void *user_data);
void ui_prompt_close(void);
bool ui_prompt_is_open(void);
