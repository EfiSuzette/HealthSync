#include "rtc_ds3231.h"

#include <stdbool.h>
#include <stdlib.h>
#include <sys/time.h>
#include <time.h>
#include "esp_log.h"

#define DS3231_ADDR       0x68
#define DS3231_REG_TIME   0x00
#define DS3231_REG_STATUS 0x0F

static const char *TAG = "RTC_DS3231";

static i2c_master_dev_handle_t s_rtc;

static uint8_t bcd_to_bin(uint8_t value)
{
    return (uint8_t)(((value >> 4) * 10) + (value & 0x0F));
}

static uint8_t bin_to_bcd(uint8_t value)
{
    return (uint8_t)(((value / 10) << 4) | (value % 10));
}

static esp_err_t read_registers(uint8_t reg, uint8_t *data, size_t length)
{
    return i2c_master_transmit_receive(s_rtc, &reg, 1, data, length, 100);
}

static bool is_leap_year(int year)
{
    return (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
}

static time_t utc_tm_to_epoch(const struct tm *utc)
{
    static const uint8_t days_in_month[] = {
        31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31
    };
    int year = utc->tm_year + 1900;
    int month = utc->tm_mon;
    int day = utc->tm_mday;

    if (year < 1970 || year > 2099 || month < 0 || month > 11 ||
        day < 1 || day > 31 || utc->tm_hour < 0 || utc->tm_hour > 23 ||
        utc->tm_min < 0 || utc->tm_min > 59 || utc->tm_sec < 0 || utc->tm_sec > 59) {
        return (time_t)-1;
    }

    int max_day = days_in_month[month] +
                  ((month == 1 && is_leap_year(year)) ? 1 : 0);
    if (day > max_day) {
        return (time_t)-1;
    }

    int64_t days = 0;
    for (int y = 1970; y < year; y++) {
        days += is_leap_year(y) ? 366 : 365;
    }
    for (int m = 0; m < month; m++) {
        days += days_in_month[m];
        if (m == 1 && is_leap_year(year)) {
            days++;
        }
    }
    days += day - 1;

    return (time_t)(days * 86400 + utc->tm_hour * 3600 +
                    utc->tm_min * 60 + utc->tm_sec);
}

esp_err_t rtc_ds3231_init(i2c_master_bus_handle_t bus)
{
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = DS3231_ADDR,
        .scl_speed_hz = 100000,
    };

    esp_err_t err = i2c_master_bus_add_device(bus, &config, &s_rtc);
    if (err != ESP_OK) {
        return err;
    }
    uint8_t status;
    err = read_registers(DS3231_REG_STATUS, &status, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Status-register read failed: %s", esp_err_to_name(err));
        return err;
    }
    if (status & 0x80) {
        ESP_LOGW(TAG, "Clock is invalid because the oscillator-stop flag is set");
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t regs[7];
    err = read_registers(DS3231_REG_TIME, regs, sizeof(regs));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Time-register read failed: %s", esp_err_to_name(err));
        return err;
    }
    // This driver supports DS3231 dates from 2000 through 2099.
    if (regs[5] & 0x80) {
        ESP_LOGW(TAG, "Clock date is invalid because the century bit is set");
        return ESP_ERR_INVALID_STATE;
    }

    struct tm rtc_time = {0};
    rtc_time.tm_sec = bcd_to_bin(regs[0] & 0x7F);
    rtc_time.tm_min = bcd_to_bin(regs[1] & 0x7F);
    if (regs[2] & 0x40) {
        uint8_t hour12 = bcd_to_bin(regs[2] & 0x1F);
        rtc_time.tm_hour = (hour12 % 12) + ((regs[2] & 0x20) ? 12 : 0);
    } else {
        rtc_time.tm_hour = bcd_to_bin(regs[2] & 0x3F);
    }
    rtc_time.tm_mday = bcd_to_bin(regs[4] & 0x3F);
    rtc_time.tm_mon = bcd_to_bin(regs[5] & 0x1F) - 1;
    rtc_time.tm_year = bcd_to_bin(regs[6]) + 100;
    rtc_time.tm_isdst = 0;

    time_t epoch = utc_tm_to_epoch(&rtc_time);
    if (epoch < 1704067200) {
        ESP_LOGW(TAG, "Clock date is earlier than the accepted minimum");
        return ESP_ERR_INVALID_STATE;
    }

    struct timeval tv = { .tv_sec = epoch, .tv_usec = 0 };
    return settimeofday(&tv, NULL) == 0 ? ESP_OK : ESP_FAIL;
}

esp_err_t rtc_ds3231_set_epoch_ms(uint64_t epoch_ms)
{
    if (s_rtc == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    time_t epoch = (time_t)(epoch_ms / 1000ULL);
    struct tm utc;
    if (gmtime_r(&epoch, &utc) == NULL || utc.tm_year < 100 || utc.tm_year > 199) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t regs[8] = {
        DS3231_REG_TIME,
        bin_to_bcd((uint8_t)utc.tm_sec),
        bin_to_bcd((uint8_t)utc.tm_min),
        bin_to_bcd((uint8_t)utc.tm_hour),
        bin_to_bcd((uint8_t)((utc.tm_wday == 0) ? 7 : utc.tm_wday)),
        bin_to_bcd((uint8_t)utc.tm_mday),
        bin_to_bcd((uint8_t)(utc.tm_mon + 1)),
        bin_to_bcd((uint8_t)(utc.tm_year - 100)),
    };

    esp_err_t err = i2c_master_transmit(s_rtc, regs, sizeof(regs), 100);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Time-register write failed: %s", esp_err_to_name(err));
        return err;
    }

    uint8_t status;
    err = read_registers(DS3231_REG_STATUS, &status, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Status-register read after time write failed: %s",
                 esp_err_to_name(err));
        return err;
    }

    uint8_t clear_osf[] = { DS3231_REG_STATUS, (uint8_t)(status & ~0x80) };
    err = i2c_master_transmit(s_rtc, clear_osf, sizeof(clear_osf), 100);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Oscillator-stop flag clear failed: %s", esp_err_to_name(err));
    }
    return err;
}
