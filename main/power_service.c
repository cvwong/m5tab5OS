#include "power_service.h"

#include <string.h>

#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define INA226_I2C_ADDRESS 0x41
#define INA226_REG_CONFIG 0x00
#define INA226_REG_BUS_VOLTAGE 0x02
#define INA226_REG_CURRENT 0x04
#define INA226_REG_CALIBRATION 0x05
#define INA226_REG_MANUFACTURER_ID 0xFE
#define INA226_REG_DIE_ID 0xFF

#define INA226_CONFIG_VALUE 0x0527
#define INA226_CALIBRATION_VALUE 3413
#define POWER_READ_INTERVAL_US 1000000
#define BATTERY_EMPTY_CELL_MV 3300
#define BATTERY_FULL_CELL_MV 4100
#define BATTERY_CHARGING_MIN_MA 10

static const char *TAG = "power_service";
static i2c_master_dev_handle_t s_ina;
static power_service_status_t s_status;
static int64_t s_last_read_us;
static bool s_failed_logged;
static bool s_have_reading;
static uint8_t s_last_percent;
static bool s_last_charging;
static esp_io_expander_handle_t s_power_expander;

static bool ina_write_reg(uint8_t reg, uint16_t value)
{
    uint8_t buffer[3] = { reg, (uint8_t)(value >> 8), (uint8_t)(value & 0xFF) };
    return i2c_master_transmit(s_ina, buffer, sizeof(buffer), 100) == ESP_OK;
}

static bool ina_read_reg(uint8_t reg, uint16_t *value)
{
    uint8_t data[2];
    if (i2c_master_transmit_receive(s_ina, &reg, 1, data, sizeof(data), 100) != ESP_OK) {
        return false;
    }
    *value = (uint16_t)(((uint16_t)data[0] << 8) | data[1]);
    return true;
}

static void enable_battery_charging(void)
{
    esp_io_expander_handle_t expander = bsp_io_expander1_init();
    if (expander == NULL) {
        ESP_LOGW(TAG, "Could not access the power expander for charging");
        return;
    }
    s_power_expander = expander;
    esp_err_t err = esp_io_expander_set_dir(expander, IO_EXPANDER_PIN_NUM_6,
                                            IO_EXPANDER_INPUT);
    if (err == ESP_OK) {
        err = esp_io_expander_set_pullupdown(expander, IO_EXPANDER_PIN_NUM_6,
                                             IO_EXPANDER_PULL_NONE);
    }
    uint32_t mask = (uint32_t)(IO_EXPANDER_PIN_NUM_5 | IO_EXPANDER_PIN_NUM_7);
    if (err == ESP_OK) {
        err = esp_io_expander_set_dir(expander, mask, IO_EXPANDER_OUTPUT);
    }
    if (err == ESP_OK) {
        err = esp_io_expander_set_output_mode(expander, mask,
                                              IO_EXPANDER_OUTPUT_MODE_PUSH_PULL);
    }
    if (err == ESP_OK) {
        err = esp_io_expander_set_level(expander, IO_EXPANDER_PIN_NUM_5, 0); /* QC enable */
    }
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(50));
        err = esp_io_expander_set_level(expander, IO_EXPANDER_PIN_NUM_7, 1); /* charge enable */
    }
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Battery charging enabled");
    } else {
        ESP_LOGW(TAG, "Could not enable battery charging: %s", esp_err_to_name(err));
    }
}

void power_service_init(void)
{
    memset(&s_status, 0, sizeof(s_status));
    s_ina = NULL;
    s_last_read_us = 0;
    s_failed_logged = false;
    s_have_reading = false;
    s_last_percent = 0;
    s_last_charging = false;
    s_power_expander = NULL;

    bsp_i2c_init();
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    if (bus == NULL) {
        ESP_LOGW(TAG, "No I2C bus for the power monitor");
        return;
    }
    enable_battery_charging();
    if (i2c_master_probe(bus, INA226_I2C_ADDRESS, 100) != ESP_OK) {
        ESP_LOGW(TAG, "INA226 not found at 0x%02X", INA226_I2C_ADDRESS);
        return;
    }
    i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = INA226_I2C_ADDRESS,
        .scl_speed_hz = 400000,
    };
    if (i2c_master_bus_add_device(bus, &config, &s_ina) != ESP_OK) {
        s_ina = NULL;
        ESP_LOGE(TAG, "Could not add the INA226");
        return;
    }
    uint16_t manufacturer = 0;
    uint16_t die = 0;
    if (!ina_read_reg(INA226_REG_MANUFACTURER_ID, &manufacturer) ||
        !ina_read_reg(INA226_REG_DIE_ID, &die) || manufacturer != 0x5449 ||
        die != 0x2260) {
        ESP_LOGW(TAG, "Unexpected INA226 ids (0x%04X / 0x%04X)", manufacturer, die);
        i2c_master_bus_rm_device(s_ina);
        s_ina = NULL;
        return;
    }
    if (!ina_write_reg(INA226_REG_CONFIG, INA226_CONFIG_VALUE) ||
        !ina_write_reg(INA226_REG_CALIBRATION, INA226_CALIBRATION_VALUE)) {
        ESP_LOGW(TAG, "Could not configure the INA226");
        i2c_master_bus_rm_device(s_ina);
        s_ina = NULL;
        return;
    }
    s_status.available = true;
    ESP_LOGI(TAG, "INA226 battery monitor initialized");
}

void power_service_tick(void)
{
    if (s_ina == NULL) {
        return;
    }
    int64_t now = esp_timer_get_time();
    if (s_last_read_us != 0 && now - s_last_read_us < POWER_READ_INTERVAL_US) {
        return;
    }
    s_last_read_us = now;
    uint16_t bus_raw = 0;
    uint16_t current_raw = 0;
    if (!ina_read_reg(INA226_REG_BUS_VOLTAGE, &bus_raw) ||
        !ina_read_reg(INA226_REG_CURRENT, &current_raw)) {
        s_status.available = false;
        if (!s_failed_logged) {
            ESP_LOGW(TAG, "Could not read the INA226");
            s_failed_logged = true;
        }
        return;
    }
    s_failed_logged = false;

    int32_t voltage_mv = (int32_t)bus_raw * 5 / 4;
    int32_t current_ma = (int32_t)(int16_t)current_raw * 3 / 10;
    if (voltage_mv < 0) {
        voltage_mv = 0;
    } else if (voltage_mv > 65535) {
        voltage_mv = 65535;
    }
    if (current_ma < -32768) {
        current_ma = -32768;
    } else if (current_ma > 32767) {
        current_ma = 32767;
    }
    int32_t cell_mv = voltage_mv / 2;
    int32_t percent = (cell_mv - BATTERY_EMPTY_CELL_MV) * 100 /
                      (BATTERY_FULL_CELL_MV - BATTERY_EMPTY_CELL_MV);
    if (percent < 0) {
        percent = 0;
    } else if (percent > 100) {
        percent = 100;
    }

    bool charging = false;
    uint32_t charger_level = 0;
    if (s_power_expander != NULL &&
        esp_io_expander_get_level(s_power_expander, IO_EXPANDER_PIN_NUM_6,
                                  &charger_level) == ESP_OK) {
        /* CHG_STAT: high while the charger is charging the battery. */
        charging = (charger_level & (uint32_t)IO_EXPANDER_PIN_NUM_6) != 0;
    } else {
        charging = current_ma < -BATTERY_CHARGING_MIN_MA;
    }
    if (!s_have_reading || (uint8_t)percent != s_last_percent ||
        charging != s_last_charging) {
        ESP_LOGI(TAG, "Battery %u%% (%u mV, %d mA)%s", (unsigned)percent,
                 (unsigned)voltage_mv, (int)current_ma, charging ? " charging" : "");
        s_have_reading = true;
        s_last_percent = (uint8_t)percent;
        s_last_charging = charging;
    }

    s_status.available = true;
    s_status.charging = charging;
    s_status.voltage_mv = (uint16_t)voltage_mv;
    s_status.current_ma = (int16_t)current_ma;
    s_status.percent = (uint8_t)percent;
}

void power_service_get_status(power_service_status_t *status)
{
    if (status != NULL) {
        *status = s_status;
    }
}
