#include "imu_monitor.h"
#include "sensor_hub.h"
#include "step_counter.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "IMU_MONITOR";

static void imu_monitor_task(void *arg)
{
    (void) arg;
    sensor_readings_t readings;

    ESP_LOGI(TAG, "IMU Monitor task started. Logging QMI8658 data and Step Count...");

    while (1) {
        // Retrieve current sensor snapshot from sensor_hub
        sensor_hub_get_readings(&readings);
        
        // Fetch cumulative step count from step_counter
        uint32_t steps = step_counter_get_count();

        // Print formatted step count, accelerometer, and gyroscope values
        ESP_LOGI(TAG, "STEPS TOTAL -> %lu steps", (unsigned long)steps);

        ESP_LOGI(TAG, "ACCEL [g]   -> X: %+.3f | Y: %+.3f | Z: %+.3f",
                 readings.accel_x, readings.accel_y, readings.accel_z);
                 
        ESP_LOGI(TAG, "GYRO  [dps] -> X: %+.2f | Y: %+.2f | Z: %+.2f",
                 readings.gyro_x, readings.gyro_y, readings.gyro_z);
                 
        ESP_LOGI(TAG, "--------------------------------------------------");

        // Log interval (500 ms = 2 Hz)
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void start_imu_monitor_task(void)
{
    xTaskCreate(imu_monitor_task, "imu_monitor_task", 3072, NULL, 2, NULL);
}