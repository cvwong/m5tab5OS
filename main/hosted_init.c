#include "hosted_init.h"

#include <stdbool.h>

#include "esp_err.h"
#include "esp_hosted.h"

/* esp_hosted 2.x initializes its transport from a startup constructor, which
 * runs before app_main can enable the Tab5's ESP32-C6 power rail. The
 * constructor's call is redirected here by the linker
 * (-Wl,--wrap=esp_hosted_init) and returns success without touching the SDIO
 * link. The Wi-Fi manager calls hosted_init_after_c6_power() and then
 * esp_hosted_init() again; that call reaches the real implementation. */
static bool s_hosted_init_allowed;

int __real_esp_hosted_init(void);

int __wrap_esp_hosted_init(void)
{
    if (!s_hosted_init_allowed) {
        return ESP_OK;
    }
    return __real_esp_hosted_init();
}

void hosted_init_after_c6_power(void)
{
    s_hosted_init_allowed = true;
}
