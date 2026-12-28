#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Allow esp_hosted_init() to reach the real implementation. Call this only
 * after app_main has enabled the Tab5's ESP32-C6 power rail. */
void hosted_init_after_c6_power(void);

#ifdef __cplusplus
}
#endif
