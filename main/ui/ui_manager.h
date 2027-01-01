#ifndef UI_MANAGER_H
#define UI_MANAGER_H

#include <stdbool.h>
#include "esp_err.h"
#include "sensor_hub.h"
#include "driver/i2c_master.h"
#include "ui/ui_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize LVGL display, CST816S touch controller, screen views, and launch SOS manager.
 * @param i2c_bus Handle to the initialized I2C master bus.
 * @return ESP_OK on success, or underlying IDF error code on failure.
 */
esp_err_t ui_manager_init(i2c_master_bus_handle_t i2c_bus);

/**
 * @brief Primary UI execution tick handler. Call periodically from app_main loop.
 *        Executes update_sos_ui() and lv_timer_handler() under lvgl_mux lock.
 */
void ui_manager_task_handler(void);

/**
 * @brief Thread-safe update of dashboard temperature and motion IMU screen labels.
 */
void ui_update_sensor_readings(const sensor_readings_t *readings);
void ui_update_dashboard_vitals(const sensor_readings_t *readings);
void ui_update_dashboard_temperature(float temp_c);
void ui_update_temperature(float temp_c);

/**
 * @brief Thread-safe update of dashboard step counter display.
 */
void ui_update_step_count(uint32_t step_count);

/**
 * @brief Thread-safe update of BLE connection state badge and toggle button labels.
 */
void ui_update_ble_status(ble_ui_state_t state);
void ui_update_battery_state(
    bool battery_present,
    bool usb_present,
    bool charging,
    uint8_t battery_percent);

/**
 * @brief Thread-safe lock-free PPG batch ingestion into SPSC ring buffer for real-time charting.
 */
void ui_ingest_ppg_batch(const ppg_batch_t *batch);

void ui_update_datetime(const char *time_text, const char *date_text);
bool ui_time_format_is_24_hour(void);

#ifdef __cplusplus
}
#endif

#endif // UI_MANAGER_H
