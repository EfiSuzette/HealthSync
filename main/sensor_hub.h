#ifndef SENSOR_HUB_H
#define SENSOR_HUB_H

#include "esp_err.h"
#include "driver/i2c_master.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MAX30102_MAX_BATCH_SAMPLES 5

typedef struct {
    uint32_t red_cnt;
    uint32_t ir_cnt;
} ppg_sample_t;

typedef struct {
    ppg_sample_t samples[MAX30102_MAX_BATCH_SAMPLES];
    uint8_t count;
    bool overflow_occurred;
    bool read_success;
} ppg_batch_t;

typedef struct {
    float temp_c;
    uint32_t red_cnt;
    uint32_t ir_cnt;
	
	uint16_t heart_rate_bpm;
	bool heart_rate_valid;
	uint8_t spo2_percent;
	bool spo2_valid;
    
	float accel_x;
    float accel_y;
    float accel_z;
    float gyro_x;
    float gyro_y;
    float gyro_z;
} sensor_readings_t;

esp_err_t sensor_hub_init(i2c_master_bus_handle_t bus_handle);
void sensor_hub_get_readings(sensor_readings_t *out_readings);
void sensor_hub_get_ble_readings(sensor_readings_t *out_readings);
void start_sensor_task(void);
void sensor_hub_set_ppg_enabled(bool enabled);
void sensor_hub_set_ppg_led_current(uint8_t current);
void sensor_hub_set_sampling_active(bool active);
void sensor_hub_set_dashboard_active(bool active);
void sensor_hub_set_temperature_enabled(bool enabled);
void sensor_hub_set_voice_listening(bool listening);
void sensor_hub_set_voice_screen_active(bool active);
void sensor_hub_set_ble_streaming_screen_active(bool active);

/**
 * @brief Reads up to MAX30102_MAX_BATCH_SAMPLES available chronological sample pairs from the MAX30102 FIFO.
 * 
 * @param[out] out_batch Pointer to ppg_batch_t structure where samples and diagnostic metadata will be stored.
 * @return esp_err_t ESP_OK on success or an I2C error code.
 */
esp_err_t max30102_read_fifo_batch(ppg_batch_t *out_batch);

#ifdef __cplusplus
}
#endif

#endif // SENSOR_HUB_H
