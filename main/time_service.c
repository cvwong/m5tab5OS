#include "time_service.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "app_settings.h"
#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "wifi_manager.h"

#define RTC_I2C_ADDRESS 0x32
#define RTC_REG_SECOND 0x10
#define RTC_REG_FLAG 0x1D
#define RTC_REG_CONTROL0 0x1E
#define RTC_REG_CONTROL1 0x1F
#define RTC_FLAG_VLF (1u << 1)
#define RTC_CTRL_STOP (1u << 6)

#define TIME_VALID_EPOCH 1700000000
#define TIME_SETTING_TZ_OFFSET "tz_offset"
#define TIME_TZ_OFFSET_ENCODING 720
#define TIME_TZ_OFFSET_MAX 1560
#define TIME_RTC_SAVE_INTERVAL 60

static const char *TAG = "time_service";
static i2c_master_dev_handle_t s_rtc;
static bool s_rtc_ready;
static int s_offset_minutes;
static time_t s_last_save;
static uint32_t s_last_ntp_count;

static uint8_t bcd_to_dec(uint8_t value)
{
    return (uint8_t)((value >> 4) * 10 + (value & 0x0F));
}

static uint8_t dec_to_bcd(uint8_t value)
{
    return (uint8_t)(((value / 10) << 4) | (value % 10));
}

static bool rtc_read_regs(uint8_t reg, uint8_t *data, size_t length)
{
    if (s_rtc == NULL) {
        return false;
    }
    return i2c_master_transmit_receive(s_rtc, &reg, 1, data, length, 100) == ESP_OK;
}

static bool rtc_write_regs(uint8_t reg, const uint8_t *data, size_t length)
{
    if (s_rtc == NULL || length + 1 > 8) {
        return false;
    }
    uint8_t buffer[8];
    buffer[0] = reg;
    memcpy(buffer + 1, data, length);
    return i2c_master_transmit(s_rtc, buffer, length + 1, 100) == ESP_OK;
}

static bool rtc_read_time(struct tm *tm)
{
    uint8_t data[7];
    if (!rtc_read_regs(RTC_REG_SECOND, data, sizeof(data))) {
        return false;
    }
    int second = bcd_to_dec(data[0] & 0x7F);
    int minute = bcd_to_dec(data[1] & 0x7F);
    int hour = bcd_to_dec(data[2] & 0x3F);
    int weekday = bcd_to_dec(data[3] & 0x07);
    int day = bcd_to_dec(data[4] & 0x3F);
    int month = bcd_to_dec(data[5] & 0x1F);
    int year = bcd_to_dec(data[6]);
    if (second > 59 || minute > 59 || hour > 23 || day < 1 || day > 31 ||
        month < 1 || month > 12 || weekday > 6) {
        return false;
    }
    memset(tm, 0, sizeof(*tm));
    tm->tm_sec = second;
    tm->tm_min = minute;
    tm->tm_hour = hour;
    tm->tm_wday = weekday;
    tm->tm_mday = day;
    tm->tm_mon = month - 1;
    tm->tm_year = year + 100;
    tm->tm_isdst = -1;
    return true;
}

static bool rtc_write_time(const struct tm *tm)
{
    if (s_rtc == NULL || tm == NULL) {
        return false;
    }
    int year = tm->tm_year + 1900;
    if (year < 2000 || year > 2099 || tm->tm_sec < 0 || tm->tm_sec > 59 ||
        tm->tm_min < 0 || tm->tm_min > 59 || tm->tm_hour < 0 || tm->tm_hour > 23 ||
        tm->tm_mday < 1 || tm->tm_mday > 31 || tm->tm_mon < 0 || tm->tm_mon > 11 ||
        tm->tm_wday < 0 || tm->tm_wday > 6) {
        return false;
    }
    uint8_t control = 0;
    if (!rtc_read_regs(RTC_REG_CONTROL0, &control, 1)) {
        return false;
    }
    uint8_t stopped = (uint8_t)(control | RTC_CTRL_STOP);
    if (!rtc_write_regs(RTC_REG_CONTROL0, &stopped, 1)) {
        return false;
    }
    uint8_t data[7] = {
        dec_to_bcd((uint8_t)tm->tm_sec),
        dec_to_bcd((uint8_t)tm->tm_min),
        dec_to_bcd((uint8_t)tm->tm_hour),
        dec_to_bcd((uint8_t)tm->tm_wday),
        dec_to_bcd((uint8_t)tm->tm_mday),
        dec_to_bcd((uint8_t)(tm->tm_mon + 1)),
        dec_to_bcd((uint8_t)(year % 100)),
    };
    bool ok = rtc_write_regs(RTC_REG_SECOND, data, sizeof(data));
    uint8_t running = (uint8_t)(control & (uint8_t)~RTC_CTRL_STOP);
    rtc_write_regs(RTC_REG_CONTROL0, &running, 1);
    if (ok) {
        uint8_t flags = 0;
        rtc_write_regs(RTC_REG_FLAG, &flags, 1);
    }
    return ok;
}

static bool rtc_init(void)
{
    if (s_rtc_ready) {
        return true;
    }
    bsp_i2c_init();
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    if (bus == NULL) {
        ESP_LOGW(TAG, "No I2C bus for the RTC");
        return false;
    }
    if (i2c_master_probe(bus, RTC_I2C_ADDRESS, 100) != ESP_OK) {
        ESP_LOGW(TAG, "RX8130 RTC not found at 0x%02X", RTC_I2C_ADDRESS);
        return false;
    }
    i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = RTC_I2C_ADDRESS,
        .scl_speed_hz = 400000,
    };
    esp_err_t err = i2c_master_bus_add_device(bus, &config, &s_rtc);
    if (err != ESP_OK) {
        s_rtc = NULL;
        ESP_LOGE(TAG, "Could not add the RTC: %s", esp_err_to_name(err));
        return false;
    }
    s_rtc_ready = true;

    /* Enable the backup battery as M5Stack's board support does. */
    uint8_t control1 = 0;
    if (rtc_read_regs(RTC_REG_CONTROL1, &control1, 1)) {
        control1 |= 0x30;
        rtc_write_regs(RTC_REG_CONTROL1, &control1, 1);
    }
    uint8_t control0 = 0;
    if (rtc_read_regs(RTC_REG_CONTROL0, &control0, 1) && (control0 & RTC_CTRL_STOP)) {
        control0 &= (uint8_t)~RTC_CTRL_STOP;
        rtc_write_regs(RTC_REG_CONTROL0, &control0, 1);
    }
    ESP_LOGI(TAG, "RX8130 RTC initialized");
    return true;
}

static void set_tz_string(int offset_minutes)
{
    char tz[16];
    if (offset_minutes == 0) {
        snprintf(tz, sizeof(tz), "UTC0");
    } else {
        int absolute = offset_minutes < 0 ? -offset_minutes : offset_minutes;
        char sign = offset_minutes > 0 ? '-' : '+';
        if (absolute % 60 == 0) {
            snprintf(tz, sizeof(tz), "UTC%c%02d", sign, absolute / 60);
        } else {
            snprintf(tz, sizeof(tz), "UTC%c%02d:%02d", sign, absolute / 60, absolute % 60);
        }
    }
    setenv("TZ", tz, 1);
    tzset();
}

static int parse_posix_offset_minutes(const char *tz)
{
    if (tz == NULL) {
        return 0;
    }
    const char *cursor = tz;
    if (*cursor == '<') {
        while (*cursor != '\0' && *cursor != '>') {
            cursor++;
        }
        if (*cursor == '>') {
            cursor++;
        }
    } else {
        while ((*cursor >= 'A' && *cursor <= 'Z') ||
               (*cursor >= 'a' && *cursor <= 'z')) {
            cursor++;
        }
    }
    int sign = 1;
    if (*cursor == '+') {
        cursor++;
    } else if (*cursor == '-') {
        sign = -1;
        cursor++;
    }
    if (*cursor < '0' || *cursor > '9') {
        return 0;
    }
    char *end = NULL;
    long hours = strtol(cursor, &end, 10);
    if (end == cursor) {
        return 0;
    }
    long minutes = 0;
    if (*end == ':') {
        char *minute_end = NULL;
        minutes = strtol(end + 1, &minute_end, 10);
        if (minute_end == end + 1) {
            minutes = 0;
        }
    }
    long total = hours * 60 + minutes;
    /* POSIX stores the value added to local time to reach UTC. */
    return (int)(-sign * total);
}

void time_service_init_timezone(void)
{
    uint32_t encoded = 0;
    if (app_settings_get_u32(TIME_SETTING_TZ_OFFSET, &encoded) &&
        encoded <= TIME_TZ_OFFSET_MAX) {
        s_offset_minutes = (int)encoded - TIME_TZ_OFFSET_ENCODING;
        set_tz_string(s_offset_minutes);
        return;
    }
    s_offset_minutes = parse_posix_offset_minutes(CONFIG_APP_TIMEZONE);
    setenv("TZ", CONFIG_APP_TIMEZONE, 1);
    tzset();
}

void time_service_init(void)
{
    s_last_save = 0;
    s_last_ntp_count = wifi_manager_ntp_sync_count();
    if (!s_rtc_ready && !rtc_init()) {
        return;
    }
    uint8_t flags = 0;
    if (rtc_read_regs(RTC_REG_FLAG, &flags, 1) && (flags & RTC_FLAG_VLF)) {
        ESP_LOGW(TAG, "RTC voltage-low flag is set");
    }
    struct tm tm;
    if (!rtc_read_time(&tm)) {
        ESP_LOGW(TAG, "Could not read the RTC time");
        return;
    }
    int year = tm.tm_year + 1900;
    if (year < 2024) {
        ESP_LOGW(TAG, "RTC time %04d-%02d-%02d %02d:%02d is not valid yet", year,
                 tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
        return;
    }
    time_t restored = mktime(&tm);
    if (restored < TIME_VALID_EPOCH) {
        ESP_LOGW(TAG, "RTC time is outside the valid range");
        return;
    }
    struct timeval tv = { .tv_sec = restored, .tv_usec = 0 };
    settimeofday(&tv, NULL);
    s_last_save = restored;
    struct tm local;
    localtime_r(&restored, &local);
    ESP_LOGI(TAG, "System time restored from RTC: %04d-%02d-%02d %02d:%02d:%02d",
             local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour,
             local.tm_min, local.tm_sec);
}

void time_service_tick(void)
{
    if (!s_rtc_ready) {
        return;
    }
    time_t now = time(NULL);
    if (now < TIME_VALID_EPOCH) {
        return;
    }
    bool save = false;
    bool ntp_changed = false;
    uint32_t count = wifi_manager_ntp_sync_count();
    if (count != s_last_ntp_count) {
        s_last_ntp_count = count;
        ntp_changed = true;
        save = true;
        ESP_LOGI(TAG, "NTP sync event");
    }
    if (s_last_save == 0 || now - s_last_save >= TIME_RTC_SAVE_INTERVAL) {
        save = true;
    }
    if (!save) {
        return;
    }
    struct tm local;
    localtime_r(&now, &local);
    if (rtc_write_time(&local)) {
        s_last_save = now;
        if (ntp_changed) {
            ESP_LOGI(TAG, "RTC updated after NTP: %04d-%02d-%02d %02d:%02d:%02d",
                     local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                     local.tm_hour, local.tm_min, local.tm_sec);
        } else {
            ESP_LOGD(TAG, "RTC updated");
        }
    } else {
        ESP_LOGW(TAG, "Could not update the RTC");
    }
}

bool time_service_set_local(int year, int month, int day, int hour, int minute)
{
    if (year < 2024 || year > 2099 || month < 1 || month > 12 || day < 1 || day > 31 ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59) {
        return false;
    }
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_isdst = -1;
    time_t value = mktime(&tm);
    if (value == (time_t)-1 || tm.tm_year != year - 1900 || tm.tm_mon != month - 1 ||
        tm.tm_mday != day || tm.tm_hour != hour || tm.tm_min != minute) {
        return false;
    }
    struct timeval tv = { .tv_sec = value, .tv_usec = 0 };
    if (settimeofday(&tv, NULL) != 0) {
        return false;
    }
    if (s_rtc_ready) {
        if (!rtc_write_time(&tm)) {
            ESP_LOGW(TAG, "Could not write the RTC");
        }
        s_last_save = value;
    }
    ESP_LOGI(TAG, "Time set to %04d-%02d-%02d %02d:%02d", year, month, day, hour, minute);
    return true;
}

int time_service_utc_offset_minutes(void)
{
    return s_offset_minutes;
}

bool time_service_set_utc_offset_minutes(int minutes)
{
    if (minutes < -720 || minutes > 840) {
        return false;
    }
    s_offset_minutes = minutes;
    set_tz_string(minutes);
    app_settings_set_u32(TIME_SETTING_TZ_OFFSET,
                         (uint32_t)(minutes + TIME_TZ_OFFSET_ENCODING));
    time_t now = time(NULL);
    if (now >= TIME_VALID_EPOCH && s_rtc_ready) {
        struct tm local;
        localtime_r(&now, &local);
        rtc_write_time(&local);
        s_last_save = now;
    }
    return true;
}

const char *time_service_ntp_server(void)
{
    return CONFIG_APP_NTP_SERVER;
}

bool time_service_time_valid(void)
{
    return time(NULL) >= TIME_VALID_EPOCH;
}
