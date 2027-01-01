#include "sensor_hub.h"
#include "ui_manager.h"
#include "ble_telemetry.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "step_counter.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <math.h>
#include "ppg_processor.h"

static const char *TAG = "SENSOR_HUB";

#define MAX30205_I2C_ADDR      		0x48
#define MAX30205_REG_TEMP      		0x00
#define MAX30205_REG_CONFIG         0x01

#define MAX30102_I2C_ADDR      		0x57
#define MAX30102_REG_FIFO_WR_PTR  	0x04
#define MAX30102_REG_OVF_COUNTER  	0x05
#define MAX30102_REG_FIFO_RD_PTR  	0x06
#define MAX30102_REG_FIFO_DATA    	0x07
#define MAX30102_REG_MODE_CFG     	0x09
#define MAX30102_REG_SPO2_CFG     	0x0A
#define MAX30102_REG_LED1_PA      	0x0C
#define MAX30102_REG_LED2_PA      	0x0D
#define MAX30102_DEFAULT_LED_CURRENT 0xB4

#define QMI8658_I2C_ADDR       		0x6B
#define QMI8658_REG_CTRL1      		0x02
#define QMI8658_REG_CTRL2      		0x03
#define QMI8658_REG_CTRL3      		0x04
#define QMI8658_REG_CTRL7      		0x08
#define QMI8658_REG_AX_L       		0x35

// Stationary offsets estimated from the supplied watch-on-table readings.
#define QMI8658_ACCEL_OFFSET_X_G       0.117f
#define QMI8658_ACCEL_OFFSET_Y_G      -0.037f
#define QMI8658_ACCEL_OFFSET_Z_G      -0.012f
#define QMI8658_GYRO_OFFSET_X_DPS    -16.2f
#define QMI8658_GYRO_OFFSET_Y_DPS      2.1f
#define QMI8658_GYRO_OFFSET_Z_DPS     -0.3f

static i2c_master_dev_handle_t g_max30205_dev = NULL;
static i2c_master_dev_handle_t g_max30102_dev = NULL;
static i2c_master_dev_handle_t g_qmi8658_dev  = NULL;

static sensor_readings_t g_latest_readings = {0};
// Publish the completed session's value and validity together for BLE readers.
static _Atomic uint32_t g_dashboard_spo2_snapshot = 0;
static _Atomic uint32_t g_dashboard_hr_snapshot = 0;
// PPG screen requests sensor state; sensor_task applies the change.
static _Atomic bool g_ppg_enabled_requested = false;
static _Atomic bool g_sampling_active_requested = false;
static _Atomic bool g_dashboard_active_requested = false;
static _Atomic bool g_voice_timing_reset_requested = false;
static _Atomic bool g_ble_streaming_screen_active = false;
static _Atomic bool g_voice_listening = false;
static _Atomic bool g_voice_screen_active = false;
static bool g_ppg_enabled = false;
static _Atomic bool g_temp_enabled_requested = false;
static _Atomic uint_least8_t g_ppg_led_current_requested =
    MAX30102_DEFAULT_LED_CURRENT;
static uint8_t g_ppg_led_current_applied = MAX30102_DEFAULT_LED_CURRENT;

#define DASHBOARD_MEASUREMENT_INTERVAL_MS 30000
#define DASHBOARD_PPG_SESSION_MS         15000
#define DASHBOARD_PPG_INITIAL_DELAY_MS   15000
#define MAX30205_INITIAL_DELAY_MS        30000

static esp_err_t max30205_init(i2c_master_bus_handle_t bus_handle)
{
    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = MAX30205_I2C_ADDR,
        .scl_speed_hz = 100000,
    };

    esp_err_t err = i2c_master_bus_add_device(
        bus_handle, &dev_config, &g_max30205_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "MAX30205 add-device failed: %s",
                 esp_err_to_name(err));
        return err;
    }

    // temporarily disable shutdown due to shutdown write failure

    /* uint8_t shutdown_cmd[2] = {MAX30205_REG_CONFIG, 0x01};
    err = i2c_master_transmit(
        g_max30205_dev, shutdown_cmd, 2, 100);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "MAX30205 shutdown write failed: %s",
                 esp_err_to_name(err));
        return err;
    } */

    return ESP_OK;
}

static esp_err_t max30102_init(i2c_master_bus_handle_t bus_handle)
{
    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = MAX30102_I2C_ADDR,
        .scl_speed_hz = 100000,
    };
    esp_err_t ret = i2c_master_bus_add_device(bus_handle, &dev_config, &g_max30102_dev);
    if (ret != ESP_OK) return ret;

    uint8_t reset_cmd[2] = {MAX30102_REG_MODE_CFG, 0x40};
    i2c_master_transmit(g_max30102_dev, reset_cmd, 2, pdMS_TO_TICKS(100));
    vTaskDelay(pdMS_TO_TICKS(50));

    uint8_t wr_ptr[2] = {MAX30102_REG_FIFO_WR_PTR, 0x00};
    uint8_t ov_cnt[2] = {MAX30102_REG_OVF_COUNTER, 0x00};
    uint8_t rd_ptr[2] = {MAX30102_REG_FIFO_RD_PTR, 0x00};
    i2c_master_transmit(g_max30102_dev, wr_ptr, 2, pdMS_TO_TICKS(100));
    i2c_master_transmit(g_max30102_dev, ov_cnt, 2, pdMS_TO_TICKS(100));
    i2c_master_transmit(g_max30102_dev, rd_ptr, 2, pdMS_TO_TICKS(100));

    // Configure SpO2 mode while keeping the sensor in shutdown.
	// Bit 7 = shutdown; bits 1:0 = SpO2 mode.
	uint8_t mode_cmd[2] = {MAX30102_REG_MODE_CFG, 0x83};
	i2c_master_transmit(g_max30102_dev, mode_cmd, 2, pdMS_TO_TICKS(100));

    // 100 Hz sample rate, 411 us pulse width, 16384 nA ADC range.
    uint8_t spo2_cmd[2] = {MAX30102_REG_SPO2_CFG, 0x67};
    i2c_master_transmit(g_max30102_dev, spo2_cmd, 2, pdMS_TO_TICKS(100));

    // Keep red and IR currents matched for the HR/SpO2 comparison.
    // 0x32 is approximately 10 mA nominal per LED.
    const uint8_t wrist_led_current = MAX30102_DEFAULT_LED_CURRENT;

    uint8_t red_pa[2] = {MAX30102_REG_LED1_PA, wrist_led_current};
    uint8_t ir_pa[2]  = {MAX30102_REG_LED2_PA, wrist_led_current};

    i2c_master_transmit(g_max30102_dev, red_pa, 2, pdMS_TO_TICKS(100));
    i2c_master_transmit(g_max30102_dev, ir_pa, 2, pdMS_TO_TICKS(100));

    ESP_LOGI(TAG, "MAX30102 PPG driver initialized successfully");
    return ESP_OK;
}

static esp_err_t max30102_set_enabled(bool enabled)
{
    if (!g_max30102_dev) {
        return ESP_ERR_INVALID_STATE;
    }

    if (enabled) {
        // Clear stale FIFO data before starting a new PPG session.
        uint8_t wr_ptr[2] = {MAX30102_REG_FIFO_WR_PTR, 0x00};
        uint8_t ovf_cnt[2] = {MAX30102_REG_OVF_COUNTER, 0x00};
        uint8_t rd_ptr[2] = {MAX30102_REG_FIFO_RD_PTR, 0x00};

        esp_err_t err = i2c_master_transmit(
            g_max30102_dev, wr_ptr, 2, pdMS_TO_TICKS(100));
        if (err != ESP_OK) return err;

        err = i2c_master_transmit(
            g_max30102_dev, ovf_cnt, 2, pdMS_TO_TICKS(100));
        if (err != ESP_OK) return err;

        err = i2c_master_transmit(
            g_max30102_dev, rd_ptr, 2, pdMS_TO_TICKS(100));
        if (err != ESP_OK) return err;
    }

    // Bit 7 controls shutdown; retain SpO2 mode in bits 1:0.
    uint8_t mode_cmd[2] = {
        MAX30102_REG_MODE_CFG,
        enabled ? 0x03 : 0x83
    };

    return i2c_master_transmit(
        g_max30102_dev, mode_cmd, 2, pdMS_TO_TICKS(100));
}

void sensor_hub_set_ppg_enabled(bool enabled)
{
    atomic_store_explicit(
        &g_ppg_enabled_requested, enabled, memory_order_relaxed);
}

void sensor_hub_set_dashboard_active(bool active)
{
    atomic_store_explicit(
        &g_dashboard_active_requested, active, memory_order_relaxed);
}

void sensor_hub_set_sampling_active(bool active)
{
    atomic_store_explicit(
        &g_sampling_active_requested, active, memory_order_relaxed);
}

void sensor_hub_set_ppg_led_current(uint8_t current)
{
    atomic_store_explicit(
        &g_ppg_led_current_requested, current, memory_order_relaxed);
}

static esp_err_t max30102_set_led_current(uint8_t current)
{
    uint8_t red_pa[2] = {MAX30102_REG_LED1_PA, current};
    uint8_t ir_pa[2] = {MAX30102_REG_LED2_PA, current};

    esp_err_t err = i2c_master_transmit(
        g_max30102_dev, red_pa, sizeof(red_pa), pdMS_TO_TICKS(100));
    if (err != ESP_OK) return err;

    return i2c_master_transmit(
        g_max30102_dev, ir_pa, sizeof(ir_pa), pdMS_TO_TICKS(100));
}

void sensor_hub_set_temperature_enabled(bool enabled)
{
    atomic_store_explicit(
        &g_temp_enabled_requested, enabled, memory_order_relaxed);
}

void sensor_hub_set_voice_listening(bool listening)
{
    atomic_store_explicit(
        &g_voice_listening, listening, memory_order_relaxed);
}

void sensor_hub_set_voice_screen_active(bool active)
{
    bool was_active = atomic_exchange_explicit(
        &g_voice_screen_active, active, memory_order_relaxed);
    if (was_active && !active) {
        // Let sensor_task restart both cadences without cross-task timer writes.
        atomic_store_explicit(
            &g_voice_timing_reset_requested, true, memory_order_relaxed);
    }
}

void sensor_hub_set_ble_streaming_screen_active(bool active)
{
    // The UI task publishes screen mode so sensor_task can choose BLE cadence safely.
    atomic_store_explicit(
        &g_ble_streaming_screen_active, active, memory_order_relaxed);
}

static esp_err_t qmi8658_init(i2c_master_bus_handle_t bus_handle)
{
    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = QMI8658_I2C_ADDR,
        .scl_speed_hz = 100000,
    };
    esp_err_t ret = i2c_master_bus_add_device(bus_handle, &dev_config, &g_qmi8658_dev);
    if (ret != ESP_OK) return ret;

    uint8_t ctrl1[2] = {QMI8658_REG_CTRL1, 0x60};
    i2c_master_transmit(g_qmi8658_dev, ctrl1, 2, pdMS_TO_TICKS(100));

    uint8_t ctrl2[2] = {QMI8658_REG_CTRL2, 0x25};
    i2c_master_transmit(g_qmi8658_dev, ctrl2, 2, pdMS_TO_TICKS(100));

    uint8_t ctrl3[2] = {QMI8658_REG_CTRL3, 0x55};
    i2c_master_transmit(g_qmi8658_dev, ctrl3, 2, pdMS_TO_TICKS(100));

    uint8_t ctrl7[2] = {QMI8658_REG_CTRL7, 0x03};
    i2c_master_transmit(g_qmi8658_dev, ctrl7, 2, pdMS_TO_TICKS(100));

    return ESP_OK;
}

esp_err_t sensor_hub_init(i2c_master_bus_handle_t bus_handle)
{
    step_counter_init(); // Initialize step counter state
    esp_err_t probe_err = i2c_master_probe(
        bus_handle, MAX30205_I2C_ADDR, 100);
    ESP_LOGI(TAG, "MAX30205 I2C probe: %s",
            esp_err_to_name(probe_err));
    ESP_ERROR_CHECK(max30205_init(bus_handle));
    ESP_ERROR_CHECK(max30102_init(bus_handle));
    ESP_ERROR_CHECK(qmi8658_init(bus_handle));
    return ESP_OK;
}

static esp_err_t max30205_read_temp(float *out_temp)
{
    if (!g_max30205_dev) return ESP_ERR_INVALID_ARG;
    uint8_t reg = MAX30205_REG_TEMP;
    uint8_t rx[2] = {0};
    esp_err_t err = i2c_master_transmit_receive(g_max30205_dev, &reg, 1, rx, 2, 100);
    if (err != ESP_OK) return err;
    int16_t raw = ((int16_t)rx[0] << 8) | rx[1];
    *out_temp = raw * 0.00390625f;
    return ESP_OK;
}

esp_err_t max30102_read_fifo_batch(ppg_batch_t *out_batch)
{
    if (!g_max30102_dev || !out_batch) return ESP_ERR_INVALID_ARG;

    out_batch->count = 0;
    out_batch->overflow_occurred = false;
    out_batch->read_success = false;

    // 1. Atomic snapshot of WR_PTR, OVF_COUNTER, and RD_PTR in one 3-byte I2C transaction
    uint8_t ptr_reg = MAX30102_REG_FIFO_WR_PTR;
    uint8_t ptr_buf[3] = {0}; // [0]=WR_PTR, [1]=OVF_COUNTER, [2]=RD_PTR
    esp_err_t err = i2c_master_transmit_receive(g_max30102_dev, &ptr_reg, 1, ptr_buf, 3, pdMS_TO_TICKS(100));
    if (err != ESP_OK) return err;

    uint8_t wr_ptr  = ptr_buf[0] & 0x1F;
    uint8_t ovf_cnt = ptr_buf[1] & 0x1F;
    uint8_t rd_ptr  = ptr_buf[2] & 0x1F;

    // 2. Process overflow log & attempt OVF_COUNTER reset
    if (ovf_cnt > 0) {
        out_batch->overflow_occurred = true;
        ESP_LOGW(TAG, "MAX30102 FIFO overflow detected: %u dropped samples", ovf_cnt);

        uint8_t clear_ovf[2] = {MAX30102_REG_OVF_COUNTER, 0x00};
        esp_err_t ovf_err = i2c_master_transmit(g_max30102_dev, clear_ovf, 2, pdMS_TO_TICKS(100));
        if (ovf_err != ESP_OK) {
            ESP_LOGE(TAG, "Critical: Failed to reset OVF_COUNTER register: %d", ovf_err);
        }
    }

    // 3. Calculate unread samples based on pointer snapshot
    uint8_t samples_available = 0;
    if (wr_ptr == rd_ptr) {
        samples_available = (ovf_cnt > 0) ? 32 : 0;
    } else if (wr_ptr > rd_ptr) {
        samples_available = wr_ptr - rd_ptr;
    } else {
        samples_available = (32 + wr_ptr) - rd_ptr;
    }

    if (samples_available == 0) {
        out_batch->read_success = true;
        return ESP_OK;
    }

    // 4. Cap batch read size to MAX30102_MAX_BATCH_SAMPLES (5) to protect task timing budget
    uint8_t samples_to_read = (samples_available > MAX30102_MAX_BATCH_SAMPLES) ? 
                               MAX30102_MAX_BATCH_SAMPLES : samples_available;

    // 5. Burst read (samples_to_read * 6) bytes from REG_FIFO_DATA (0x07)
    uint8_t fifo_reg = MAX30102_REG_FIFO_DATA;
    uint8_t rx_buf[MAX30102_MAX_BATCH_SAMPLES * 6] = {0};
    err = i2c_master_transmit_receive(g_max30102_dev, &fifo_reg, 1, rx_buf, samples_to_read * 6, pdMS_TO_TICKS(100));
    if (err != ESP_OK) {
        return err; // read_success remains false; overflow diagnostic preserved
    }

    // 6. Parse 6-byte sample pairs into batch array in chronological order
    for (uint8_t i = 0; i < samples_to_read; i++) {
        uint8_t *p = &rx_buf[i * 6];
        out_batch->samples[i].red_cnt = (((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2]) & 0x03FFFF;
        out_batch->samples[i].ir_cnt  = (((uint32_t)p[3] << 16) | ((uint32_t)p[4] << 8) | p[5]) & 0x03FFFF;
    }

    out_batch->count = samples_to_read;
    out_batch->read_success = true;
    return ESP_OK;
}

static esp_err_t qmi8658_read_accel_gyro(float *ax, float *ay, float *az, float *gx, float *gy, float *gz)
{
    if (!g_qmi8658_dev) return ESP_ERR_INVALID_ARG;
    uint8_t reg = QMI8658_REG_AX_L;
    uint8_t rx[12] = {0};
    esp_err_t err = i2c_master_transmit_receive(g_qmi8658_dev, &reg, 1, rx, 12, pdMS_TO_TICKS(100));
    if (err != ESP_OK) return err;

    int16_t raw_ax = ((int16_t)rx[1] << 8) | rx[0];
    int16_t raw_ay = ((int16_t)rx[3] << 8) | rx[2];
    int16_t raw_az = ((int16_t)rx[5] << 8) | rx[4];

    int16_t raw_gx = ((int16_t)rx[7] << 8) | rx[6];
    int16_t raw_gy = ((int16_t)rx[9] << 8) | rx[8];
    int16_t raw_gz = ((int16_t)rx[11] << 8) | rx[10];

    *ax = raw_ax / 4096.0f;
    *ay = raw_ay / 4096.0f;
    *az = raw_az / 4096.0f;
    *gx = raw_gx / 32.0f;
    *gy = raw_gy / 32.0f;
    *gz = raw_gz / 32.0f;

    // Subtract stationary sensor bias so flat X/Y and stationary gyro approach zero.
    *ax -= QMI8658_ACCEL_OFFSET_X_G;
    *ay -= QMI8658_ACCEL_OFFSET_Y_G;
    *az -= QMI8658_ACCEL_OFFSET_Z_G;
    *gx -= QMI8658_GYRO_OFFSET_X_DPS;
    *gy -= QMI8658_GYRO_OFFSET_Y_DPS;
    *gz -= QMI8658_GYRO_OFFSET_Z_DPS;

    return ESP_OK;
}

void sensor_hub_get_readings(sensor_readings_t *out_readings)
{
    if (out_readings) {
        *out_readings = g_latest_readings;
    }
}

void sensor_hub_get_ble_readings(sensor_readings_t *out_readings)
{
    if (out_readings == NULL) {
        return;
    }

    sensor_hub_get_readings(out_readings);
    if (!atomic_load_explicit(&g_ppg_enabled_requested, memory_order_relaxed)) {
        // Keep the Dashboard result visible until the next session completes.
        uint32_t snapshot = atomic_load_explicit(
            &g_dashboard_spo2_snapshot, memory_order_relaxed);
        out_readings->spo2_percent = (uint8_t)(snapshot & 0xffU);
        out_readings->spo2_valid = (snapshot & 0x100U) != 0;
        uint32_t hr_snapshot = atomic_load_explicit(
            &g_dashboard_hr_snapshot, memory_order_relaxed);
        out_readings->heart_rate_bpm = (uint16_t)(hr_snapshot & 0xffffU);
        out_readings->heart_rate_valid = (hr_snapshot & 0x10000U) != 0;
    }
}

/**
 * @brief Main sensor sampling and dispatch task.
 * 
 * Runs on a 50 Hz nominal periodic schedule using vTaskDelayUntil().
 * 
 * SCHEDULING CADENCE:
 * - IMU (QMI8658) + Step Counter: Evaluated every tick (20 ms / 50 Hz nominal).
 * - PPG (MAX30102) FIFO batch drain: Evaluated every tick (20 ms) to match 100 Hz generation.
 * - UI & BLE notifications: Sub-sampled every 10 ticks (~200 ms).
 * - Dashboard and apps tile use timed MAX30102 sessions; PPG owns its cadence.
 * - MAX30205's first read is delayed 30 seconds; afterward it is read every
 *   second on its screen and every 30 seconds otherwise.
 */
static void sensor_task(void *arg)
{
    (void) arg;
    TickType_t xLastWakeTime = xTaskGetTickCount();
    const TickType_t sensor_task_start_tick = xLastWakeTime;
    const TickType_t xFrequency = pdMS_TO_TICKS(20); // 20 ms period = 50 Hz nominal
    
    uint32_t tick_counter = 0;
    bool dashboard_session_active = false;
    bool dashboard_session_started_once = false;
    TickType_t dashboard_last_session_start = 0;
    TickType_t dashboard_session_start = 0;
    TickType_t last_temp_read_tick = 0;
    bool temp_read_started = false;
    bool temperature_screen_was_active = false;

    ESP_LOGI(TAG, "Sensor task started on 50 Hz nominal periodic schedule");

    while (1) {
        // Enforce periodic execution (subject to I2C completion times and task preemption)
        vTaskDelayUntil(&xLastWakeTime, xFrequency);

        TickType_t now_tick = xTaskGetTickCount();
        bool dashboard_active = atomic_load_explicit(
            &g_dashboard_active_requested, memory_order_relaxed);
        bool reset_voice_timing = atomic_exchange_explicit(
            &g_voice_timing_reset_requested, false, memory_order_relaxed);
        bool sampling_active = atomic_load_explicit(
            &g_sampling_active_requested, memory_order_relaxed);
        bool temperature_screen_active = atomic_load_explicit(
            &g_temp_enabled_requested, memory_order_relaxed);
        bool ble_streaming_screen_active = atomic_load_explicit(
            &g_ble_streaming_screen_active, memory_order_relaxed);
        bool voice_listening = atomic_load_explicit(
            &g_voice_listening, memory_order_relaxed);
        bool voice_screen_active = atomic_load_explicit(
            &g_voice_screen_active, memory_order_relaxed);
        bool readings_snapshot_due = false;

        if (reset_voice_timing) {
            // Offset PPG so its +30-second snapshot aligns with temperature after Voice.
            dashboard_last_session_start = now_tick -
                pdMS_TO_TICKS(DASHBOARD_PPG_INITIAL_DELAY_MS);
            dashboard_session_started_once = true;
            last_temp_read_tick = now_tick;
            temp_read_started = true;
            dashboard_session_active = false;
        }

        bool initial_dashboard_session_due =
            (now_tick - sensor_task_start_tick) >=
                pdMS_TO_TICKS(DASHBOARD_PPG_INITIAL_DELAY_MS);
        bool next_dashboard_session_due =
            dashboard_session_started_once &&
            (now_tick - dashboard_last_session_start) >=
                pdMS_TO_TICKS(DASHBOARD_MEASUREMENT_INTERVAL_MS);

        // Offset the first 15-second PPG session so it ends with the first
        // 30-second temperature read and aligns later sessions to that cadence.
        // Defer PPG sessions during capture; IMU sampling remains enabled.
        if (sampling_active && !voice_listening && !voice_screen_active &&
            !dashboard_session_active &&
            ((!dashboard_session_started_once &&
              initial_dashboard_session_due) ||
             next_dashboard_session_due)) {
            dashboard_session_active = true;
            dashboard_session_started_once = true;
            dashboard_session_start = now_tick;
            dashboard_last_session_start = now_tick;
        }

        // Keep timed MAX30102 sessions off specialized screens to reduce shared I2C load.
        if (!sampling_active || voice_listening || voice_screen_active) {
            dashboard_session_active = false;
        }

        TickType_t temp_interval = pdMS_TO_TICKS(
            temperature_screen_active ? 1000 :
                                        DASHBOARD_MEASUREMENT_INTERVAL_MS);
        bool temperature_screen_just_opened =
            temperature_screen_active && !temperature_screen_was_active;
        bool first_temp_read_due =
            (now_tick - sensor_task_start_tick) >=
                pdMS_TO_TICKS(MAX30205_INITIAL_DELAY_MS);
        bool temperature_read_due =
            (!temp_read_started && first_temp_read_due) ||
            (temp_read_started &&
             (temperature_screen_just_opened ||
              (now_tick - last_temp_read_tick) >= temp_interval));
        // Pause temperature polling for the full Voice screen visit.
        if (temperature_read_due && !voice_listening && !voice_screen_active) {
            float temp_c;
            esp_err_t err = max30205_read_temp(&temp_c);

            if (err == ESP_OK) {
                g_latest_readings.temp_c = temp_c;
            } else {
                ESP_LOGW(TAG, "MAX30205 temperature read failed: %s",
                        esp_err_to_name(err));
                g_latest_readings.temp_c = NAN;
            }

            last_temp_read_tick = now_tick;
            temp_read_started = true;
            readings_snapshot_due = true;

            if (temperature_screen_active) {
                ui_update_temperature(g_latest_readings.temp_c);
            }
            if (dashboard_active) {
                // Temperature refreshes must not replace the PPG snapshot fields.
                ui_update_dashboard_temperature(g_latest_readings.temp_c);
            }
        }
        temperature_screen_was_active = temperature_screen_active;

        // 1. Nominal 50 Hz IMU acquisition & Step Counter evaluation
        if (g_qmi8658_dev) {
            if (qmi8658_read_accel_gyro(&g_latest_readings.accel_x, 
                                        &g_latest_readings.accel_y, 
                                        &g_latest_readings.accel_z,
                                        &g_latest_readings.gyro_x,  
                                        &g_latest_readings.gyro_y,  
                                        &g_latest_readings.gyro_z) == ESP_OK) {

                // Pass synchronized 50 Hz accel (g) and gyro (deg/s) samples.
                if (step_counter_process_sample(g_latest_readings.accel_x, 
                                               g_latest_readings.accel_y, 
                                               g_latest_readings.accel_z,
                                               g_latest_readings.gyro_x,
                                               g_latest_readings.gyro_y,
                                               g_latest_readings.gyro_z)) {
                    // Retrieve cumulative count once on step detection
                    uint32_t current_steps = step_counter_get_count();

                    // Update AMOLED display
                    ui_update_step_count(current_steps);

                    // Notify BLE client
                    ble_telemetry_notify_step_count(current_steps);
                }
            }
        }

        // 2. Apply requested MAX30102 state changes in the sensor task.
		bool ppg_requested = atomic_load_explicit(
			&g_ppg_enabled_requested, memory_order_relaxed);
		bool ppg_should_be_enabled = !voice_listening &&
			!voice_screen_active &&
			(ppg_requested || dashboard_session_active);

		if (ppg_should_be_enabled != g_ppg_enabled) {
			esp_err_t state_err = max30102_set_enabled(ppg_should_be_enabled);

			if (state_err == ESP_OK) {
				g_ppg_enabled = ppg_should_be_enabled;

				// Reset at session start so a new estimate uses only fresh samples.
				if (g_ppg_enabled) {
					ppg_processor_reset();
				}

                ESP_LOGI(
                    TAG,
                    "MAX30102 PPG %s",
                    g_ppg_enabled ? "enabled" : "shutdown"
                );
            } else {
                ESP_LOGE(
                    TAG,
                    "Failed to change MAX30102 state: %s",
                    esp_err_to_name(state_err)
                );
            }
        }

        uint8_t requested_led_current = (uint8_t)atomic_load_explicit(
            &g_ppg_led_current_requested, memory_order_relaxed);
        if (requested_led_current != g_ppg_led_current_applied) {
            esp_err_t led_err = max30102_set_led_current(requested_led_current);
            if (led_err == ESP_OK) {
                g_ppg_led_current_applied = requested_led_current;
            } else {
                ESP_LOGW(TAG, "Failed to update MAX30102 LED current: %s",
                         esp_err_to_name(led_err));
            }
        }

        // Read and log actual MAX30102 FIFO samples.
        if (g_ppg_enabled) {
            ppg_batch_t batch;
            esp_err_t ppg_err = max30102_read_fifo_batch(&batch);

            if (ppg_err == ESP_OK && batch.read_success && batch.count > 0) {
				for (uint8_t i = 0; i < batch.count; i++) {
					ppg_processor_process_sample(
						batch.samples[i].red_cnt,
						batch.samples[i].ir_cnt
					);
				}

				ppg_processor_get_hr(
					&g_latest_readings.heart_rate_bpm,
					&g_latest_readings.heart_rate_valid
				);

				ppg_processor_get_spo2(
					&g_latest_readings.spo2_percent,
					&g_latest_readings.spo2_valid
				);

				g_latest_readings.red_cnt =
					batch.samples[batch.count - 1].red_cnt;

				g_latest_readings.ir_cnt =
					batch.samples[batch.count - 1].ir_cnt;

				ui_ingest_ppg_batch(&batch);

#if CONFIG_HEALTHSYNC_ENABLE_PPG_FIFO_DIAGNOSTICS
            // Keep repeated FIFO failures out of routine logs unless diagnosing PPG.
            } else if (ppg_err != ESP_OK) {
                ESP_LOGW(TAG, "PPG FIFO batch read failed: %s",
                         esp_err_to_name(ppg_err));
#endif
            }
        }

        // Refresh SpO2 validity every tick, including when FIFO reads stop.
        ppg_processor_check_timeouts();
        ppg_processor_get_spo2(
            &g_latest_readings.spo2_percent,
            &g_latest_readings.spo2_valid);

        if (dashboard_session_active &&
            (xTaskGetTickCount() - dashboard_session_start) >=
                pdMS_TO_TICKS(DASHBOARD_PPG_SESSION_MS)) {
            dashboard_session_active = false;
            // Capture even an invalid result so a failed session clears stale data.
            uint32_t spo2_snapshot = g_latest_readings.spo2_percent |
                (g_latest_readings.spo2_valid ? 0x100U : 0U);
            atomic_store_explicit(
                &g_dashboard_spo2_snapshot, spo2_snapshot, memory_order_relaxed);
            // Hold the completed HR result with its validity until the next session.
            uint32_t hr_snapshot = g_latest_readings.heart_rate_bpm |
                (g_latest_readings.heart_rate_valid ? 0x10000U : 0U);
            atomic_store_explicit(
                &g_dashboard_hr_snapshot, hr_snapshot, memory_order_relaxed);
            ui_update_dashboard_vitals(&g_latest_readings);
            readings_snapshot_due = true;
        }

        tick_counter++;

        // 3. Send the combined packet every ~200 ms on every screen so IMU
        // telemetry stays live; measurement events add prompt vitals snapshots.
        if (tick_counter % 10 == 0) {
            ui_update_sensor_readings(&g_latest_readings);
            sensor_readings_t ble_readings;
            sensor_hub_get_ble_readings(&ble_readings);
            ble_telemetry_notify_readings(&ble_readings);
        } else if (!ble_streaming_screen_active && readings_snapshot_due) {
            // Send immediately after the sensor event, even between UI refreshes.
            sensor_readings_t ble_readings;
            sensor_hub_get_ble_readings(&ble_readings);
            ble_telemetry_notify_readings(&ble_readings);
        }

        if (tick_counter >= 100) tick_counter = 0;
    }
}

void start_sensor_task(void)
{
    xTaskCreate(sensor_task, "sensor_task", 3072, NULL, 3, NULL);
}
