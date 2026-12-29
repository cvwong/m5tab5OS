#include "keyboard_service.h"

#include <string.h>

#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_io_expander.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#define TAG "tab5_keyboard"

/* The BSP's internal bus uses CONFIG_BSP_I2C_NUM; use the other controller. */
#if CONFIG_BSP_I2C_NUM == 0
#define KEYBOARD_I2C_PORT I2C_NUM_1
#else
#define KEYBOARD_I2C_PORT I2C_NUM_0
#endif

#define KEYBOARD_I2C_ADDRESS 0x6D
#define KEYBOARD_I2C_SDA GPIO_NUM_0
#define KEYBOARD_I2C_SCL GPIO_NUM_1
#define KEYBOARD_I2C_HZ 100000
#define KEYBOARD_I2C_TIMEOUT_MS 50

#define KEYBOARD_REG_INT_CFG 0x00
#define KEYBOARD_REG_INT_STATUS 0x01
#define KEYBOARD_REG_EVENT_COUNT 0x02
#define KEYBOARD_REG_MODE 0x10
#define KEYBOARD_REG_CHAR_LENGTH 0x40
#define KEYBOARD_REG_CHAR_BASE 0x50
#define KEYBOARD_REG_VERSION 0xFE

#define KEYBOARD_MODE_CHARACTER 2

#define KEYBOARD_QUEUE_LENGTH 32
#define KEYBOARD_POLL_MS 10
#define KEYBOARD_PROBE_MS 500
#define KEYBOARD_MODE_CHECK_MS 2000
#define KEYBOARD_TASK_STACK 4096
#define KEYBOARD_TASK_PRIORITY 4
#define KEYBOARD_TASK_CORE 0

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_device;
static QueueHandle_t s_queue;
static bool s_started;
static volatile bool s_connected;

static esp_err_t keyboard_read_bytes(uint8_t reg, uint8_t *data, size_t length)
{
    if (s_device == NULL || data == NULL || length == 0) {
        return ESP_ERR_INVALID_STATE;
    }
    return i2c_master_transmit_receive(s_device, &reg, 1, data, length,
                                       KEYBOARD_I2C_TIMEOUT_MS);
}

static esp_err_t keyboard_read_reg(uint8_t reg, uint8_t *value)
{
    return keyboard_read_bytes(reg, value, 1);
}

static esp_err_t keyboard_write_reg(uint8_t reg, uint8_t value)
{
    if (s_device == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t data[2] = {reg, value};
    return i2c_master_transmit(s_device, data, sizeof(data), KEYBOARD_I2C_TIMEOUT_MS);
}

/*
 * The keyboard is on Ext.Port1.  M5Stack's Tab5 board setup enables its 5 V
 * rail through the board I/O expander; the Espressif BSP leaves that output
 * unconfigured, so enable it before probing.
 */
static void keyboard_enable_external_power(void)
{
    esp_io_expander_handle_t expander = bsp_io_expander_init();
    if (expander == NULL) {
        ESP_LOGW(TAG, "Could not access the I/O expander for Ext.Port1 power");
        return;
    }
    esp_err_t err = esp_io_expander_set_dir(expander, IO_EXPANDER_PIN_NUM_2,
                                            IO_EXPANDER_OUTPUT);
    if (err == ESP_OK) {
        err = esp_io_expander_set_output_mode(expander, IO_EXPANDER_PIN_NUM_2,
                                              IO_EXPANDER_OUTPUT_MODE_PUSH_PULL);
    }
    if (err == ESP_OK) {
        err = esp_io_expander_set_level(expander, IO_EXPANDER_PIN_NUM_2, 1);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not enable Ext.Port1 5 V: %s", esp_err_to_name(err));
    }
}

static bool keyboard_probe(void)
{
    uint8_t int_config = 0;
    if (keyboard_read_reg(KEYBOARD_REG_INT_CFG, &int_config) != ESP_OK) {
        return false;
    }
    if (keyboard_write_reg(KEYBOARD_REG_MODE, KEYBOARD_MODE_CHARACTER) != ESP_OK) {
        return false;
    }
    (void)keyboard_write_reg(KEYBOARD_REG_EVENT_COUNT, 0);
    (void)keyboard_write_reg(KEYBOARD_REG_INT_STATUS, 0);

    uint8_t version = 0;
    if (keyboard_read_reg(KEYBOARD_REG_VERSION, &version) == ESP_OK) {
        ESP_LOGI(TAG, "Tab5 keyboard detected at 0x%02x (firmware 0x%02x)",
                 KEYBOARD_I2C_ADDRESS, version);
    } else {
        ESP_LOGI(TAG, "Tab5 keyboard detected at 0x%02x", KEYBOARD_I2C_ADDRESS);
    }
    s_connected = true;
    return true;
}

static bool keyboard_poll_events(void)
{
    uint8_t status = 0;
    if (keyboard_read_reg(KEYBOARD_REG_INT_STATUS, &status) != ESP_OK) {
        return false;
    }
    if ((status & 0x07) == 0) {
        return true;
    }

    uint8_t count = 0;
    if (keyboard_read_reg(KEYBOARD_REG_EVENT_COUNT, &count) != ESP_OK) {
        return false;
    }

    for (uint8_t i = 0; i < count && i < 32; ++i) {
        uint8_t length = 0;
        if (keyboard_read_reg(KEYBOARD_REG_CHAR_LENGTH, &length) != ESP_OK) {
            return false;
        }
        if (length == 0) {
            break;
        }
        if (length > 15) {
            return false;
        }
        uint8_t buffer[KEYBOARD_EVENT_TEXT_SIZE] = {0};
        if (keyboard_read_bytes(KEYBOARD_REG_CHAR_BASE, buffer, (size_t)length + 1u) != ESP_OK) {
            return false;
        }
        keyboard_event_t event = {0};
        event.modifier = buffer[0];
        memcpy(event.text, &buffer[1], length);
        event.text[length] = '\0';
        if (xQueueSend(s_queue, &event, 0) != pdTRUE) {
            ESP_LOGW(TAG, "Key queue full, dropping '%s'", event.text);
        }
    }
    (void)keyboard_write_reg(KEYBOARD_REG_INT_STATUS, 0);
    return true;
}

static void keyboard_task(void *arg)
{
    (void)arg;
    bool present = false;
    uint8_t failures = 0;
    TickType_t last_mode_check = 0;

    vTaskDelay(pdMS_TO_TICKS(100));

    for (;;) {
        if (!present) {
            if (keyboard_probe()) {
                present = true;
                failures = 0;
                last_mode_check = xTaskGetTickCount();
            } else {
                vTaskDelay(pdMS_TO_TICKS(KEYBOARD_PROBE_MS));
            }
            continue;
        }

        if ((xTaskGetTickCount() - last_mode_check) >= pdMS_TO_TICKS(KEYBOARD_MODE_CHECK_MS)) {
            last_mode_check = xTaskGetTickCount();
            uint8_t mode = 0;
            if (keyboard_read_reg(KEYBOARD_REG_MODE, &mode) != ESP_OK) {
                failures++;
            } else {
                failures = 0;
                if (mode != KEYBOARD_MODE_CHARACTER) {
                    ESP_LOGI(TAG, "Restoring Character mode (was %u)", mode);
                    (void)keyboard_write_reg(KEYBOARD_REG_MODE, KEYBOARD_MODE_CHARACTER);
                    (void)keyboard_write_reg(KEYBOARD_REG_EVENT_COUNT, 0);
                    (void)keyboard_write_reg(KEYBOARD_REG_INT_STATUS, 0);
                }
            }
        }

        if (!keyboard_poll_events()) {
            failures++;
        } else {
            failures = 0;
        }
        if (failures >= 3) {
            present = false;
            s_connected = false;
            ESP_LOGW(TAG, "Tab5 keyboard disconnected");
            vTaskDelay(pdMS_TO_TICKS(KEYBOARD_PROBE_MS));
            continue;
        }
        vTaskDelay(pdMS_TO_TICKS(KEYBOARD_POLL_MS));
    }
}

esp_err_t keyboard_service_start(void)
{
    if (s_started) {
        return ESP_OK;
    }

    if (s_queue == NULL) {
        s_queue = xQueueCreate(KEYBOARD_QUEUE_LENGTH, sizeof(keyboard_event_t));
        if (s_queue == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    keyboard_enable_external_power();

    if (s_bus == NULL) {
        const i2c_master_bus_config_t bus_config = {
            .i2c_port = KEYBOARD_I2C_PORT,
            .sda_io_num = KEYBOARD_I2C_SDA,
            .scl_io_num = KEYBOARD_I2C_SCL,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .intr_priority = 0,
            .trans_queue_depth = 0,
            .flags =
                {
                    .enable_internal_pullup = true,
                    .allow_pd = false,
                },
        };
        esp_err_t err = i2c_new_master_bus(&bus_config, &s_bus);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Could not create keyboard I2C bus: %s", esp_err_to_name(err));
            return err;
        }

        const i2c_device_config_t device_config = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = KEYBOARD_I2C_ADDRESS,
            .scl_speed_hz = KEYBOARD_I2C_HZ,
            .scl_wait_us = 0,
            .flags =
                {
                    .disable_ack_check = false,
                },
        };
        err = i2c_master_bus_add_device(s_bus, &device_config, &s_device);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Could not add keyboard I2C device: %s", esp_err_to_name(err));
            i2c_del_master_bus(s_bus);
            s_bus = NULL;
            return err;
        }
    }

    if (xTaskCreatePinnedToCore(keyboard_task, "tab5_keyboard", KEYBOARD_TASK_STACK, NULL,
                                KEYBOARD_TASK_PRIORITY, NULL, KEYBOARD_TASK_CORE) != pdPASS) {
        ESP_LOGE(TAG, "Could not create keyboard task");
        return ESP_ERR_NO_MEM;
    }
    s_started = true;
    return ESP_OK;
}

bool keyboard_service_take_event(keyboard_event_t *event)
{
    if (s_queue == NULL || event == NULL) {
        return false;
    }
    return xQueueReceive(s_queue, event, 0) == pdTRUE;
}

bool keyboard_service_connected(void)
{
    return s_connected;
}
