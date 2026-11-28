#include "rtc_pcf85063.h"

#include <stdbool.h>
#include <stdlib.h>
#include <sys/time.h>
#include <time.h>

#include "esp_log.h"

#define PCF85063_ADDR         0x51
#define PCF85063_REG_CONTROL1 0x00
#define PCF85063_REG_SECONDS  0x04
#define PCF85063_CONTROL_EXT_TEST (1U << 7)
#define PCF85063_CONTROL_STOP     (1U << 5)
#define PCF85063_CONTROL_12_24    (1U << 1)
#define PCF85063_SECONDS_OS       (1U << 7)

static const char *TAG = "RTC_PCF85063";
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

static esp_err_t write_registers(uint8_t reg, const uint8_t *data, size_t length)
{
    uint8_t buffer[8];
    if (length > sizeof(buffer) - 1) {
        return ESP_ERR_INVALID_SIZE;
    }

    buffer[0] = reg;
    for (size_t i = 0; i < length; i++) {
        buffer[i + 1] = data[i];
    }
    return i2c_master_transmit(s_rtc, buffer, length + 1, 100);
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

esp_err_t rtc_pcf85063_init(i2c_master_bus_handle_t bus)
{
    const i2c_device_config_t config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = PCF85063_ADDR,
        .scl_speed_hz = 100000,
    };

    esp_err_t err = i2c_master_bus_add_device(bus, &config, &s_rtc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C device registration failed: %s", esp_err_to_name(err));
        return err;
    }

    uint8_t control1;
    err = read_registers(PCF85063_REG_CONTROL1, &control1, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Control register read failed: %s", esp_err_to_name(err));
        return err;
    }

    // Keep the RTC running in 24-hour mode and leave external test mode.
    control1 &= (uint8_t)~(PCF85063_CONTROL_EXT_TEST |
                           PCF85063_CONTROL_STOP |
                           PCF85063_CONTROL_12_24);
    err = write_registers(PCF85063_REG_CONTROL1, &control1, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Control register write failed: %s", esp_err_to_name(err));
        return err;
    }

    uint8_t regs[7];
    err = read_registers(PCF85063_REG_SECONDS, regs, sizeof(regs));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Clock register read failed: %s", esp_err_to_name(err));
        return err;
    }
    if (regs[0] & PCF85063_SECONDS_OS) {
        ESP_LOGW(TAG, "RTC oscillator-stop flag is set; waiting for BLE time sync");
        return ESP_ERR_INVALID_STATE;
    }

    struct tm utc = {0};
    utc.tm_sec = bcd_to_bin(regs[0] & 0x7F);
    utc.tm_min = bcd_to_bin(regs[1] & 0x7F);
    utc.tm_hour = bcd_to_bin(regs[2] & 0x3F);
    utc.tm_mday = bcd_to_bin(regs[3] & 0x3F);
    utc.tm_wday = regs[4] & 0x07;
    utc.tm_mon = bcd_to_bin(regs[5] & 0x1F) - 1;
    utc.tm_year = bcd_to_bin(regs[6]) + 100;

    time_t epoch = utc_tm_to_epoch(&utc);
    if (epoch < 1704067200) {
        ESP_LOGW(TAG, "RTC date is earlier than the accepted minimum");
        return ESP_ERR_INVALID_STATE;
    }

    struct timeval tv = { .tv_sec = epoch, .tv_usec = 0 };
    if (settimeofday(&tv, NULL) != 0) {
        ESP_LOGE(TAG, "Failed to restore system time from RTC");
        return ESP_FAIL;
    }
    return ESP_OK;
}

esp_err_t rtc_pcf85063_set_epoch_ms(uint64_t epoch_ms)
{
    if (s_rtc == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    time_t epoch = (time_t)(epoch_ms / 1000ULL);
    struct tm utc;
    if (gmtime_r(&epoch, &utc) == NULL || utc.tm_year < 100 || utc.tm_year > 199) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t regs[7] = {
        bin_to_bcd((uint8_t)utc.tm_sec),
        bin_to_bcd((uint8_t)utc.tm_min),
        bin_to_bcd((uint8_t)utc.tm_hour),
        bin_to_bcd((uint8_t)utc.tm_mday),
        (uint8_t)utc.tm_wday,
        bin_to_bcd((uint8_t)(utc.tm_mon + 1)),
        bin_to_bcd((uint8_t)(utc.tm_year - 100)),
    };

    // Write seconds through year together so the RTC cannot roll over mid-update.
    esp_err_t err = write_registers(PCF85063_REG_SECONDS, regs, sizeof(regs));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Clock register write failed: %s", esp_err_to_name(err));
    }
    return err;
}
