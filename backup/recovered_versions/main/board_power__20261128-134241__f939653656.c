#include "board_power.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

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
    esp_err_t err;

    write_buf[0] = TCA9554_REG_CONFIG;
    write_buf[1] = 0xF8;
    err = i2c_master_transmit(dev_handle, write_buf, 2, pdMS_TO_TICKS(100));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TCA9554 config write failed: %s", esp_err_to_name(err));
        i2c_master_bus_rm_device(dev_handle);
        return err;
    }

    write_buf[0] = TCA9554_REG_OUTPUT;
    write_buf[1] = 0xF8;
    err = i2c_master_transmit(dev_handle, write_buf, 2, pdMS_TO_TICKS(100));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TCA9554 power-off write failed: %s", esp_err_to_name(err));
        i2c_master_bus_rm_device(dev_handle);
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(100));

    write_buf[1] = 0xFF;
    err = i2c_master_transmit(dev_handle, write_buf, 2, pdMS_TO_TICKS(100));
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "TCA9554 power-on write failed: %s", esp_err_to_name(err));
        i2c_master_bus_rm_device(dev_handle);
        return err;
    }
    i2c_master_bus_rm_device(dev_handle);
    ESP_LOGI(TAG, "Peripheral power reset complete.");
    return ESP_OK;
    }
