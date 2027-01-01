#include "battery_monitor.h"

#include <cstring>

#include "esp_log.h"

#define XPOWERS_CHIP_AXP2101
#include "XPowersLib.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "ui/ui_manager.h"

static constexpr uint8_t PMU_I2C_ADDRESS = 0x34;
static constexpr TickType_t BATTERY_POLL_PERIOD = pdMS_TO_TICKS(5000);
static const char *TAG = "BATTERY_MONITOR";

static i2c_master_dev_handle_t pmu_device = nullptr;
static XPowersPMU pmu;

static int pmu_register_read(
    uint8_t device_address,
    uint8_t register_address,
    uint8_t *data,
    uint8_t length)
{
    (void)device_address;
    if (data == nullptr || length == 0) {
        return -1;
    }

    esp_err_t err = i2c_master_transmit_receive(
        pmu_device, &register_address, 1, data, length, pdMS_TO_TICKS(100));
    return err == ESP_OK ? 0 : -1;
}

static int pmu_register_write(
    uint8_t device_address,
    uint8_t register_address,
    uint8_t *data,
    uint8_t length)
{
    (void)device_address;
    if (data == nullptr || length == 0 || length > 31) {
        return -1;
    }

    uint8_t write_buffer[32];
    write_buffer[0] = register_address;
    std::memcpy(&write_buffer[1], data, length);
    esp_err_t err = i2c_master_transmit(
        pmu_device, write_buffer, length + 1, pdMS_TO_TICKS(100));
    return err == ESP_OK ? 0 : -1;
}

static void battery_monitor_task(void *argument)
{
    (void)argument;

    while (true) {
        bool battery_present = pmu.isBatteryConnect();
        bool usb_present = pmu.isVbusIn();
        bool charging = battery_present && pmu.isCharging();
        int percent = battery_present ? pmu.getBatteryPercent() : 0;
        if (percent < 0) {
            percent = 0;
        } else if (percent > 100) {
            percent = 100;
        }

        ui_update_battery_state(
            battery_present, usb_present, charging,
            static_cast<uint8_t>(percent));
        vTaskDelay(BATTERY_POLL_PERIOD);
    }
}

esp_err_t battery_monitor_init(i2c_master_bus_handle_t i2c_bus)
{
    i2c_device_config_t device_config = {};
    device_config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    device_config.device_address = PMU_I2C_ADDRESS;
    device_config.scl_speed_hz = 100000;
    esp_err_t err = i2c_master_bus_add_device(
        i2c_bus, &device_config, &pmu_device);
    if (err != ESP_OK) {
        return err;
    }

    if (!pmu.begin(PMU_I2C_ADDRESS, pmu_register_read, pmu_register_write)) {
        i2c_master_bus_rm_device(pmu_device);
        pmu_device = nullptr;
        return ESP_FAIL;
    }

    pmu.enableBattDetection();
    pmu.enableBattVoltageMeasure();
    pmu.enableVbusVoltageMeasure();
    // The board has no battery temperature sensor on the PMU TS pin.
    pmu.disableTSPinMeasure();

    // Let the AXP2101 handle shutdown while the ESP32 is still running.
    if (!pmu.setPowerKeyPressOffTime(XPOWERS_POWEROFF_4S)) {
        ESP_LOGW(TAG, "Could not set PWR shutdown hold time to 4 seconds");
    }
    // Require a deliberate long press to power the board on as well.
    if (!pmu.setPowerKeyPressOnTime(XPOWERS_POWERON_2S)) {
        ESP_LOGW(TAG, "Could not set PWR startup hold time to 2 seconds");
    }

    if (xTaskCreate(
            battery_monitor_task, "battery_monitor", 4096, nullptr, 4,
            nullptr) != pdPASS) {
        i2c_master_bus_rm_device(pmu_device);
        pmu_device = nullptr;
        return ESP_ERR_NO_MEM;
    }

    return ESP_OK;
}
