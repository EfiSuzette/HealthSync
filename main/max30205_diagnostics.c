#include "max30205_diagnostics.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "MAX30205_DIAG";

#define MAX30205_I2C_ADDRESS 0x48
#define MAX30205_ADDRESS_FIRST 0x40
#define MAX30205_ADDRESS_LAST  0x5F

static const char *known_device_at_address(uint8_t address)
{
    switch (address) {
    case 0x48: return "configured MAX30205 address";
    case 0x51: return "PCF85063 address; response is ambiguous";
    case 0x57: return "MAX30102 address; response is ambiguous";
    default: return "possible MAX30205 address";
    }
}

void max30205_diagnostics_probe(i2c_master_bus_handle_t bus, const char *checkpoint)
{
    esp_err_t configured_address_err = ESP_ERR_NOT_FOUND;
    bool found_address = false;
    for (uint8_t address = MAX30205_ADDRESS_FIRST;
         address <= MAX30205_ADDRESS_LAST; ++address) {
        esp_err_t err = i2c_master_probe(bus, address, 100);
        if (address == MAX30205_I2C_ADDRESS) {
            configured_address_err = err;
        }
        if (err == ESP_OK) {
            found_address = true;
            ESP_LOGI(TAG, "%s: ACK at 0x%02X (%s)", checkpoint,
                     address, known_device_at_address(address));
        }
    }
    if (!found_address) {
        ESP_LOGW(TAG, "%s: no ACK in MAX30205 address range 0x%02X-0x%02X",
                 checkpoint, MAX30205_ADDRESS_FIRST, MAX30205_ADDRESS_LAST);
    }
    ESP_LOGI(TAG, "%s: configured MAX30205 address 0x%02X: %s", checkpoint,
             MAX30205_I2C_ADDRESS, esp_err_to_name(configured_address_err));

    if (configured_address_err == ESP_OK) {
        esp_err_t err;
        i2c_device_config_t config = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = MAX30205_I2C_ADDRESS,
            .scl_speed_hz = 100000,
        };
        i2c_master_dev_handle_t device = NULL;
        uint8_t reg = 0x00;
        uint8_t data[2] = {0};
        err = i2c_master_bus_add_device(bus, &config, &device);
        if (err == ESP_OK) {
            err = i2c_master_transmit(device, &reg, 1, 100);
            ESP_LOGI(TAG, "%s: temperature pointer write: %s", checkpoint,
                     esp_err_to_name(err));
        }
        if (err == ESP_OK) {
            err = i2c_master_receive(device, data, sizeof(data), 100);
            ESP_LOGI(TAG, "%s: temperature data read: %s", checkpoint,
                     esp_err_to_name(err));
        }
        if (err == ESP_OK) {
            int16_t raw = (int16_t)(((uint16_t)data[0] << 8) | data[1]);
            ESP_LOGI(TAG, "%s: temperature read OK, raw=0x%02X%02X, %.4f C",
                     checkpoint, data[0], data[1], raw * (1.0f / 256.0f));
        }
        if (device != NULL) {
            i2c_master_bus_rm_device(device);
        }
    }
}

static void diagnostics_task(void *arg)
{
    i2c_master_bus_handle_t bus = (i2c_master_bus_handle_t)arg;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(10000));
        max30205_diagnostics_probe(bus, "periodic");
    }
}

void max30205_diagnostics_start(i2c_master_bus_handle_t bus)
{
    if (xTaskCreate(diagnostics_task, "i2c_diag", 3072, bus, 1, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Could not create diagnostics task");
    }
}
