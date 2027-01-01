#include "sensor_monitor.h"
#include "sensor_hub.h"
#include "ppg_processor.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "SENSOR_MONITOR";

static void sensor_monitor_task(void *arg)
{
    (void)arg;

    sensor_readings_t readings;
    uint64_t start_time_us = 0;
    uint64_t last_log_us = 0;
    uint32_t previous_red = 0;
    uint32_t previous_ir = 0;
    bool have_previous_sample = false;

    ESP_LOGI(TAG, "Waiting for valid PPG readings...");

    while (1) {
        sensor_hub_get_readings(&readings);

        if (readings.red_cnt == 0 || readings.ir_cnt == 0) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        // The hub exposes the latest sample, so skip polls that did not
        // observe a new red/IR pair.
        if (have_previous_sample &&
            readings.red_cnt == previous_red &&
            readings.ir_cnt == previous_ir) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        previous_red = readings.red_cnt;
        previous_ir = readings.ir_cnt;
        have_previous_sample = true;

        uint64_t now_us = esp_timer_get_time();

        if (start_time_us == 0) {
            start_time_us = now_us;
            ESP_LOGI(TAG, "PPG detected. Starting raw CSV logging.");
            esp_rom_printf(
                "PPG_RAW,elapsed_ms,red,ir,heart_rate_bpm,heart_rate_valid,"
                "spo2_percent,spo2_valid,spo2_reason,red_dc,ir_dc,"
                "red_acdc_ppm,ir_acdc_ppm,ratio_x10000,"
                "median_ratio_x10000,"
                "hr_window_bpm_x10,hr_peak_count,hr_interval_count,"
                "hr_consistent_interval_count,hr_median_interval_samples_x10,"
                "hr_i0,hr_i1,hr_i2,hr_i3,hr_i4,hr_i5,hr_i6,hr_i7,hr_i8,hr_i9\n");
        }

        if (last_log_us != 0 && now_us - last_log_us < 1000000ULL) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        last_log_us = now_us;

        uint32_t elapsed_ms =
            (uint32_t)((now_us - start_time_us) / 1000ULL);
        ppg_spo2_diagnostics_t diagnostics;
        ppg_hr_diagnostics_t hr_diagnostics;
        ppg_processor_get_spo2_diagnostics(&diagnostics);
        ppg_processor_get_hr_diagnostics(&hr_diagnostics);

        esp_rom_printf(
            "PPG_RAW,%lu,%lu,%lu,%u,%u,%u,%u,%u,%lu,%lu,%lu,%lu,%lu,%lu,"
            "%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u\n",
            (unsigned long)elapsed_ms,
            (unsigned long)readings.red_cnt,
            (unsigned long)readings.ir_cnt,
            (unsigned int)readings.heart_rate_bpm,
            readings.heart_rate_valid ? 1U : 0U,
            (unsigned int)readings.spo2_percent,
            readings.spo2_valid ? 1U : 0U,
            (unsigned int)diagnostics.reason,
            (unsigned long)diagnostics.red_dc,
            (unsigned long)diagnostics.ir_dc,
            (unsigned long)diagnostics.red_acdc_ppm,
            (unsigned long)diagnostics.ir_acdc_ppm,
            (unsigned long)diagnostics.ratio_x10000,
            (unsigned long)diagnostics.median_ratio_x10000,
            (unsigned int)hr_diagnostics.window_bpm_x10,
            (unsigned int)hr_diagnostics.peak_count,
            (unsigned int)hr_diagnostics.interval_count,
            (unsigned int)hr_diagnostics.consistent_interval_count,
            (unsigned int)hr_diagnostics.median_interval_samples_x10,
            (unsigned int)hr_diagnostics.intervals[0],
            (unsigned int)hr_diagnostics.intervals[1],
            (unsigned int)hr_diagnostics.intervals[2],
            (unsigned int)hr_diagnostics.intervals[3],
            (unsigned int)hr_diagnostics.intervals[4],
            (unsigned int)hr_diagnostics.intervals[5],
            (unsigned int)hr_diagnostics.intervals[6],
            (unsigned int)hr_diagnostics.intervals[7],
            (unsigned int)hr_diagnostics.intervals[8],
            (unsigned int)hr_diagnostics.intervals[9]
        );

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void start_sensor_monitor_task(void)
{
    xTaskCreate(
        sensor_monitor_task,
        "sensor_monitor_task",
        3072,
        NULL,
        2,
        NULL
    );
}
