#include "storage.h"

#include <stdio.h>

#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "usb/msc_host_vfs.h"

static const char *TAG = "storage";

static bool s_sd_mounted;
static bool s_usb_mounted;
static QueueHandle_t s_usb_queue;
static msc_host_device_handle_t s_usb_device;
static msc_host_vfs_handle_t s_usb_vfs;

typedef struct {
    bool connected;
    union {
        uint8_t address;
        msc_host_device_handle_t handle;
    } data;
} usb_message_t;

static void usb_event_callback(const msc_host_event_t *event, void *arg)
{
    (void)arg;
    if (s_usb_queue == NULL) {
        return;
    }
    usb_message_t message = {0};
    if (event->event == MSC_DEVICE_CONNECTED) {
        message.connected = true;
        message.data.address = event->device.address;
    } else if (event->event == MSC_DEVICE_DISCONNECTED) {
        message.connected = false;
        message.data.handle = event->device.handle;
    } else {
        return;
    }
    xQueueSend(s_usb_queue, &message, 0);
}

static void usb_storage_task(void *arg)
{
    (void)arg;
    usb_message_t message;
    for (;;) {
        if (xQueueReceive(s_usb_queue, &message, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (message.connected) {
            if (s_usb_device != NULL) {
                ESP_LOGW(TAG, "A second USB storage device was ignored");
                continue;
            }
            esp_err_t err = msc_host_install_device(message.data.address, &s_usb_device);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "Could not install USB storage: %s", esp_err_to_name(err));
                s_usb_device = NULL;
                continue;
            }
            const esp_vfs_fat_mount_config_t mount_config = {
                .format_if_mount_failed = false,
                .max_files = 5,
                .allocation_unit_size = 8192,
            };
            err = msc_host_vfs_register(s_usb_device, STORAGE_USB_ROOT, &mount_config,
                                       &s_usb_vfs);
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "Could not mount USB storage: %s", esp_err_to_name(err));
                msc_host_uninstall_device(s_usb_device);
                s_usb_device = NULL;
                s_usb_vfs = NULL;
                s_usb_mounted = false;
                continue;
            }
            s_usb_mounted = true;
            ESP_LOGI(TAG, "USB storage mounted at %s", STORAGE_USB_ROOT);
        } else if (s_usb_device != NULL &&
                   (message.data.handle == NULL || message.data.handle == s_usb_device)) {
            if (s_usb_vfs != NULL) {
                msc_host_vfs_unregister(s_usb_vfs);
                s_usb_vfs = NULL;
            }
            msc_host_uninstall_device(s_usb_device);
            s_usb_device = NULL;
            s_usb_mounted = false;
            ESP_LOGI(TAG, "USB storage unmounted");
        }
    }
}

void storage_init(void)
{
    esp_err_t err = bsp_sdcard_mount();
    if (err == ESP_OK) {
        s_sd_mounted = true;
        ESP_LOGI(TAG, "TF card mounted at %s", STORAGE_SD_ROOT);
    } else {
        s_sd_mounted = false;
        ESP_LOGW(TAG, "TF card not mounted: %s", esp_err_to_name(err));
    }

    s_usb_queue = xQueueCreate(4, sizeof(usb_message_t));
    if (s_usb_queue == NULL) {
        ESP_LOGW(TAG, "Could not allocate the USB event queue");
        return;
    }

    esp_err_t usb_err = bsp_usb_host_start(BSP_USB_HOST_POWER_MODE_USB_DEV, true);
    if (usb_err != ESP_OK) {
        ESP_LOGW(TAG, "USB host could not start: %s", esp_err_to_name(usb_err));
        return;
    }

    const msc_host_driver_config_t msc_config = {
        .create_backround_task = true,
        .task_priority = 5,
        .stack_size = 4096,
        .callback = usb_event_callback,
    };
    usb_err = msc_host_install(&msc_config);
    if (usb_err != ESP_OK) {
        ESP_LOGW(TAG, "USB mass-storage driver could not start: %s", esp_err_to_name(usb_err));
        return;
    }
    if (xTaskCreate(usb_storage_task, "usb_storage", 4096, NULL, 5, NULL) != pdPASS) {
        ESP_LOGW(TAG, "Could not create the USB storage task");
    }
}

bool storage_sd_mounted(void)
{
    return s_sd_mounted;
}

bool storage_usb_mounted(void)
{
    return s_usb_mounted;
}

bool storage_any_mounted(void)
{
    return s_sd_mounted || s_usb_mounted;
}
