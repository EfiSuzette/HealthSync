#include "board_power.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "bsp/esp32_s3_touch_amoled_1_8.h"

static const char *TAG = "BOARD_POWER";

#define TCA9554_I2C_ADDR   0x20
#define TCA9554_REG_OUTPUT 0x01
#define TCA9554_REG_CONFIG 0x03

esp_err_t power_cycle_peripherals(i2c_master_bus_handle_t bus_handle)
{
    ESP_LOGI(TAG, "Power-cycling display and touch via TCA9554...");
    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = TCA9554_I2C_ADDR,
        .scl_speed_hz = 100000,
    };
    i2c_master_dev_handle_t dev_handle;
    esp_err_t ret = i2c_master_bus_add_device(bus_handle, &dev_config, &dev_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add TCA9554 device: %s", esp_err_to_name(ret));
        return ret;
    }

    uint8_t write_buf[2];
    write_buf[0] = TCA9554_REG_CONFIG;
    write_buf[1] = 0xF8;
    ret = i2c_master_transmit(dev_handle, write_buf, 2, pdMS_TO_TICKS(100));
    if (ret != ESP_OK) goto cleanup;

    write_buf[0] = TCA9554_REG_OUTPUT;
    write_buf[1] = 0xF8;
    ret = i2c_master_transmit(dev_handle, write_buf, 2, pdMS_TO_TICKS(100));
    if (ret != ESP_OK) goto cleanup;
    vTaskDelay(pdMS_TO_TICKS(100));

    write_buf[1] = 0xFF;
    ret = i2c_master_transmit(dev_handle, write_buf, 2, pdMS_TO_TICKS(100));
    if (ret != ESP_OK) goto cleanup;
    vTaskDelay(pdMS_TO_TICKS(200));

cleanup:
    i2c_master_bus_rm_device(dev_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "TCA9554 power-cycle transaction failed: %s", esp_err_to_name(ret));
        return ret;
    }
    ESP_LOGI(TAG, "Peripheral power reset complete.");
    return ESP_OK;
}

esp_err_t board_display_set_brightness(uint8_t brightness_percent)
{
    return bsp_display_brightness_set(brightness_percent);
}

esp_err_t board_display_sleep(void)
{
    return bsp_display_backlight_off();
}

esp_err_t board_display_wake(uint8_t brightness_percent)
{
    /* Restore the user's configured level rather than forcing full brightness. */
    return board_display_set_brightness(brightness_percent);
}
