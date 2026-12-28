#pragma once

#include "app.h"

void app_shell_init(void);

/** Request an application switch. The switch happens outside the event callback. */
void app_shell_open(const char *id);
void app_shell_open_with_arg(const char *id, const char *arg);
void app_shell_home(void);

/** Rebuild the shell and reopen the current app (theme/language changes). */
void app_shell_rebuild(void);

/** Start provisioning if needed, then show the Wi-Fi setup panel. */
void app_shell_show_wifi_setup(void);

/** Show the on-device Wi-Fi scan and connect screen. */
void app_shell_show_wifi_networks(void);

const app_descriptor_t *app_shell_current(void);
const char *app_shell_launch_arg(void);

void app_shell_set_sidebar_visible(bool visible);
bool app_shell_sidebar_visible(void);

#define APP_SETTING_SIDEBAR "sidebar"
#define APP_SETTING_SHORTCUTS "shortcuts"
