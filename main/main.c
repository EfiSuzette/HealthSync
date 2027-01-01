#include "esp_log.h"
#include "nvs_flash.h"
#include "bsp/esp32_s3_touch_amoled_1_8.h"
#include "lvgl.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_power.h"
#include "battery_monitor.h"
#include "sensor_hub.h"
#include "ui_manager.h"
#include "ble_telemetry.h"
#include "voice_journal.h"

#include "sensor_monitor.h"
#include "imu_monitor.h"
#include "max30205_diagnostics.h"

#include "sys_reset.h"
#include "rtc_pcf85063.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <sys/time.h>

static const char *TAG = "MAIN_APP";

void app_main(void)
{
    ESP_LOGI(TAG, "Starting HealthSync Watch System...");

    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    esp_err_t journal_err = voice_journal_init();
    if (journal_err != ESP_OK) {
        ESP_LOGE(TAG, "Voice journal unavailable: %s",
                 esp_err_to_name(journal_err));
    }

    ESP_LOGI(TAG, "Initializing BSP I2C bus...");
    ESP_ERROR_CHECK(bsp_i2c_init());
    i2c_master_bus_handle_t i2c_bus = bsp_i2c_get_handle();

    ESP_ERROR_CHECK(power_cycle_peripherals(i2c_bus));
    vTaskDelay(pdMS_TO_TICKS(100)); // Allow sensor rails to settle

#if CONFIG_HEALTHSYNC_ENABLE_MAX30205_DIAGNOSTICS
    max30205_diagnostics_probe(i2c_bus, "after power cycle");
#endif

    setenv("TZ", "MYT-8", 1);
    tzset();

    esp_err_t rtc_err = rtc_pcf85063_init(i2c_bus);
    if (rtc_err != ESP_OK) {
        ESP_LOGW(TAG, "RTC time unavailable: %s", esp_err_to_name(rtc_err));
    }
	
    ESP_ERROR_CHECK(sys_reset_btn_init()); // Initialize GPIO0 software reset handler

    ESP_ERROR_CHECK(sensor_hub_init(i2c_bus));

#if CONFIG_HEALTHSYNC_ENABLE_MAX30205_DIAGNOSTICS
    max30205_diagnostics_probe(i2c_bus, "after sensor init");
#endif

    ESP_ERROR_CHECK(ui_manager_init(i2c_bus));
#if CONFIG_HEALTHSYNC_ENABLE_MAX30205_DIAGNOSTICS
    max30205_diagnostics_probe(i2c_bus, "after UI init");
    max30205_diagnostics_start(i2c_bus);
#endif
    esp_err_t battery_err = battery_monitor_init(i2c_bus);
    if (battery_err != ESP_OK) {
        ESP_LOGW(TAG, "Battery monitor unavailable: %s",
                 esp_err_to_name(battery_err));
    }
    ESP_ERROR_CHECK(ble_telemetry_init());

    start_sensor_task();

    #if CONFIG_HEALTHSYNC_ENABLE_SENSOR_MONITOR
        start_sensor_monitor_task();
    #endif
    
    
    #if CONFIG_HEALTHSYNC_ENABLE_IMU_MONITOR
        start_imu_monitor_task();
    #endif

    ESP_LOGI(TAG, "HealthSync Watch initialization complete.");

    TickType_t last_clock_update = xTaskGetTickCount();
    while (1) {
        ui_manager_task_handler(); // Safely executes update_sos_ui() & lv_timer_handler() under lvgl_mux

        if ((xTaskGetTickCount() - last_clock_update) >= pdMS_TO_TICKS(1000)) {
            last_clock_update = xTaskGetTickCount();

            struct timeval now;
            if (gettimeofday(&now, NULL) == 0 && now.tv_sec >= 1704067200) {
                struct tm local_time;
                if (localtime_r(&now.tv_sec, &local_time) != NULL) {
                    char time_text[12];
                    char date_text[24];
                    const char *time_format = ui_time_format_is_24_hour()
                        ? "%H:%M"
                        : "%I:%M %p";
                    strftime(time_text, sizeof(time_text), time_format, &local_time);
                    strftime(date_text, sizeof(date_text), "%a, %d %b %Y", &local_time);
                    ui_update_datetime(time_text, date_text);
                }
            } else {
                ui_update_datetime("--:--", "Date not set");
            }
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
