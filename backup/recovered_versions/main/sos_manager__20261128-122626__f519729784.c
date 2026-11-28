#include "sos_manager.h"
#include "sensor_hub.h"
#include "ble_telemetry.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include <math.h>
#include <string.h>

static const char *TAG = "SOS_MANAGER";

#define VARIANCE_BUF_SIZE       25 // 25 samples @ 50Hz = 500ms rolling window
#define CMD_QUEUE_DEPTH         8
#define NOMINAL_SAMPLE_STEP_MS  20 // 50 Hz sampling loop

static SemaphoreHandle_t g_sos_mutex = NULL;
static QueueHandle_t g_sos_cmd_queue = NULL;
static TaskHandle_t g_sos_task_handle = NULL;

static sos_state_t g_sos_state = SOS_STATE_UNINITIALIZED;
static sos_trigger_type_t g_trigger_type = SOS_TRIGGER_NONE;

static uint32_t g_assessment_timer_ms = 0;
static uint32_t g_sustained_recovery_ms = 0;
static uint32_t g_countdown_timer_ms = 0;
static uint32_t g_unhandled_timer_ms = 0;

static float g_accel_buf[VARIANCE_BUF_SIZE];
static uint8_t g_buf_idx = 0;
static bool g_buf_filled = false;

static float calculate_accel_variance(float new_sample, bool *out_window_ready)
{
    g_accel_buf[g_buf_idx] = new_sample;
    g_buf_idx = (g_buf_idx + 1) % VARIANCE_BUF_SIZE;
    if (g_buf_idx == 0) {
        g_buf_filled = true;
    }

    if (!g_buf_filled) {
        if (out_window_ready) *out_window_ready = false;
        return 0.0f;
    }

    if (out_window_ready) *out_window_ready = true;

    float sum = 0.0f;
    for (uint8_t i = 0; i < VARIANCE_BUF_SIZE; i++) {
        sum += g_accel_buf[i];
    }
    float mean = sum / (float)VARIANCE_BUF_SIZE;

    float var_sum = 0.0f;
    for (uint8_t i = 0; i < VARIANCE_BUF_SIZE; i++) {
        float diff = g_accel_buf[i] - mean;
        var_sum += diff * diff;
    }
    return var_sum / (float)VARIANCE_BUF_SIZE;
}

static void reset_variance_buffer_internal(void)
{
    memset(g_accel_buf, 0, sizeof(g_accel_buf));
    g_buf_idx = 0;
    g_buf_filled = false;
}

static void apply_command_to_state_internal(sos_cmd_t cmd)
{
    switch (cmd) {
        case SOS_CMD_MANUAL_START:
            if (g_sos_state == SOS_STATE_IDLE) {
                g_sos_state = SOS_STATE_MANUAL_CONFIRM_PENDING;
                g_trigger_type = SOS_TRIGGER_MANUAL;
                ESP_LOGI(TAG, "Manual SOS requested -> Pending Confirmation");
            }
            break;

        case SOS_CMD_MANUAL_CONFIRM:
            if (g_sos_state == SOS_STATE_MANUAL_CONFIRM_PENDING) {
                g_sos_state = SOS_STATE_ACTIVE_LOCAL;
                ESP_LOGW(TAG, "Manual SOS confirmed -> SOS_STATE_ACTIVE_LOCAL");
            }
            break;

        case SOS_CMD_FALL_CONFIRM:
            if (g_sos_state == SOS_STATE_FALL_CONFIRMATION_PENDING) {
                g_countdown_timer_ms = 0;
                g_sos_state = SOS_STATE_ACTIVE_LOCAL;
                ESP_LOGW(TAG, "Fall SOS confirmed by user -> SOS_STATE_ACTIVE_LOCAL");
            }
            break;
        case SOS_CMD_CANCEL:
            g_sos_state = SOS_STATE_IDLE;
            g_trigger_type = SOS_TRIGGER_NONE;
            g_assessment_timer_ms = 0;
            g_sustained_recovery_ms = 0;
            g_countdown_timer_ms = 0;
            reset_variance_buffer_internal();
            break;
        case SOS_CMD_NONE:
            break;
    }
}

static void sos_task(void *pvParameters)
{
    (void)pvParameters;
    sensor_readings_t readings;
    TickType_t scheduled_wake_tick = xTaskGetTickCount();
    TickType_t last_exec_tick = scheduled_wake_tick;

    while (1) {
        vTaskDelayUntil(&scheduled_wake_tick, pdMS_TO_TICKS(NOMINAL_SAMPLE_STEP_MS));

        TickType_t current_tick = xTaskGetTickCount();
        uint32_t elapsed_wall_ms = (current_tick - last_exec_tick) * portTICK_PERIOD_MS;
        last_exec_tick = current_tick;
        if (elapsed_wall_ms == 0) elapsed_wall_ms = NOMINAL_SAMPLE_STEP_MS;

        // Fetch IMU Snapshot & numerical sanity validation
        sensor_hub_get_readings(&readings);

        bool sample_valid = !(isnan(readings.accel_x) || isnan(readings.accel_y) || isnan(readings.accel_z) ||
                              fabsf(readings.accel_x) > 16.0f || fabsf(readings.accel_y) > 16.0f || fabsf(readings.accel_z) > 16.0f ||
                              isnan(readings.gyro_x)  || isnan(readings.gyro_y)  || isnan(readings.gyro_z));

        float accel_mag = 1.0f;
        float gyro_mag  = 0.0f;
        float variance  = 0.0f;
        bool window_ready = false;

        if (sample_valid) {
            accel_mag = sqrtf(readings.accel_x * readings.accel_x +
                              readings.accel_y * readings.accel_y +
                              readings.accel_z * readings.accel_z);

            gyro_mag  = sqrtf(readings.gyro_x * readings.gyro_x +
                              readings.gyro_y * readings.gyro_y +
                              readings.gyro_z * readings.gyro_z);

            variance = calculate_accel_variance(accel_mag, &window_ready);
        } else {
            reset_variance_buffer_internal();
        }

        // State Machine Processing under Mutex Lock
        if (xSemaphoreTake(g_sos_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
            uint32_t total_deadline_delta_ms = elapsed_wall_ms + g_unhandled_timer_ms;
            g_unhandled_timer_ms = 0;

            sos_state_t previous_state = g_sos_state;
            bool cancel_processed = false;
            sos_cmd_t cmd;

            while (xQueueReceive(g_sos_cmd_queue, &cmd, 0) == pdTRUE) {
                apply_command_to_state_internal(cmd);
                if (cmd == SOS_CMD_CANCEL) {
                    cancel_processed = true;
                }
            }
            if (!cancel_processed) {
                switch (g_sos_state) {
                    case SOS_STATE_IDLE:
                        if (sample_valid &&
                            accel_mag >= CONFIG_SOS_FALL_IMPACT_ACCEL_G &&
                            gyro_mag >= CONFIG_SOS_FALL_IMPACT_GYRO_DPS) {
                            g_sos_state = SOS_STATE_FALL_SUSPECTED;
                            g_trigger_type = SOS_TRIGGER_FALL_DETECTED;
                            g_assessment_timer_ms = CONFIG_SOS_FALL_ASSESSMENT_MS;
                            g_sustained_recovery_ms = 0;
                            reset_variance_buffer_internal();
                            ESP_LOGW(TAG, "Fall suspected! Impact: Accel %.2fg, Gyro %.2fdps", accel_mag, gyro_mag);
                        }
                        break;

                    case SOS_STATE_MANUAL_CONFIRM_PENDING:
                        break;

                    case SOS_STATE_FALL_SUSPECTED:
                        if (sample_valid && window_ready && (variance > CONFIG_SOS_FALL_VARIANCE_THRESHOLD)) {
                            g_sustained_recovery_ms += NOMINAL_SAMPLE_STEP_MS;
                            if (g_sustained_recovery_ms >= CONFIG_SOS_FALL_RECOVERY_SUSTAINED_MS) {
                                g_sos_state = SOS_STATE_IDLE;
                                g_trigger_type = SOS_TRIGGER_NONE;
                                g_assessment_timer_ms = 0;
                                g_sustained_recovery_ms = 0;
                                reset_variance_buffer_internal();
                                ESP_LOGI(TAG, "Recovery motion detected. Fall alert dismissed.");
                                break;
                            }
                        } else {
                            g_sustained_recovery_ms = 0;
                        }

                        if (g_assessment_timer_ms <= total_deadline_delta_ms) {
                            g_assessment_timer_ms = 0;
                            g_countdown_timer_ms = CONFIG_SOS_CONFIRMATION_COUNTDOWN_MS;
                            g_sos_state = SOS_STATE_FALL_CONFIRMATION_PENDING;
                            ESP_LOGW(TAG, "Assessment ended. Starting 15s auto-countdown.");
                        } else {
                            g_assessment_timer_ms -= total_deadline_delta_ms;
                        }
                        break;

                    case SOS_STATE_FALL_CONFIRMATION_PENDING:
                        if (g_countdown_timer_ms <= total_deadline_delta_ms) {
                            g_countdown_timer_ms = 0;
                            g_sos_state = SOS_STATE_ACTIVE_LOCAL;
                            ESP_LOGW(TAG, "15s Countdown expired -> LOCAL SOS ACTIVE");
                        } else {
                            g_countdown_timer_ms -= total_deadline_delta_ms;
                        }
                        break;

                    case SOS_STATE_ACTIVE_LOCAL:
                    case SOS_STATE_UNINITIALIZED:
                        break;
                }
            }
            // Snapshot the resulting state while still holding the mutex.
            sos_state_t current_state = g_sos_state;
            xSemaphoreGive(g_sos_mutex);

            // Notify only when SOS becomes active or an active SOS ends.
            if (previous_state != current_state) {
                if (current_state == SOS_STATE_ACTIVE_LOCAL) {
                    ble_telemetry_notify_sos_status(true);
                } else if (previous_state == SOS_STATE_ACTIVE_LOCAL) {
                    ble_telemetry_notify_sos_status(false);
                }
            }
        } else {
            g_unhandled_timer_ms += elapsed_wall_ms;
        }
    }
}

esp_err_t sos_manager_init(void)
{
    g_sos_mutex = xSemaphoreCreateMutex();
    if (!g_sos_mutex) {
        g_sos_state = SOS_STATE_UNINITIALIZED;
        return ESP_ERR_NO_MEM;
    }

    g_sos_cmd_queue = xQueueCreate(CMD_QUEUE_DEPTH, sizeof(sos_cmd_t));
    if (!g_sos_cmd_queue) {
        vSemaphoreDelete(g_sos_mutex);
        g_sos_mutex = NULL;
        g_sos_state = SOS_STATE_UNINITIALIZED;
        return ESP_ERR_NO_MEM;
    }

    g_sos_state = SOS_STATE_IDLE;
    g_trigger_type = SOS_TRIGGER_NONE;
    g_assessment_timer_ms = 0;
    g_sustained_recovery_ms = 0;
    g_countdown_timer_ms = 0;
    g_unhandled_timer_ms = 0;

    reset_variance_buffer_internal();

    BaseType_t ret = xTaskCreate(sos_task, "sos_task", 3072, NULL, 4, &g_sos_task_handle);
    if (ret != pdPASS) {
        vQueueDelete(g_sos_cmd_queue);
        vSemaphoreDelete(g_sos_mutex);
        g_sos_cmd_queue = NULL;
        g_sos_mutex = NULL;
        g_sos_task_handle = NULL;
        g_sos_state = SOS_STATE_UNINITIALIZED;
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "SOS Manager initialized successfully.");
    return ESP_OK;
}

static esp_err_t send_sos_cmd(sos_cmd_t cmd)
{
    if (!g_sos_cmd_queue) return ESP_ERR_INVALID_STATE;
    return (xQueueSend(g_sos_cmd_queue, &cmd, 0) == pdTRUE) ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t sos_request_manual_activation(void)
{
    return send_sos_cmd(SOS_CMD_MANUAL_START);
}

esp_err_t sos_confirm_manual_activation(void)
{
    return send_sos_cmd(SOS_CMD_MANUAL_CONFIRM);
}

esp_err_t sos_confirm_fall_activation(void)
{
    if (sos_get_state() == SOS_STATE_FALL_CONFIRMATION_PENDING) {
        return send_sos_cmd(SOS_CMD_FALL_CONFIRM);
    }
    return ESP_ERR_INVALID_STATE;
}

esp_err_t sos_request_cancel(void)
{
    return send_sos_cmd(SOS_CMD_CANCEL);
}

sos_state_t sos_get_state(void)
{
    if (!g_sos_mutex) return SOS_STATE_UNINITIALIZED;
    sos_state_t st = SOS_STATE_UNINITIALIZED;
    if (xSemaphoreTake(g_sos_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        st = g_sos_state;
        xSemaphoreGive(g_sos_mutex);
    }
    return st;
}

sos_trigger_type_t sos_get_trigger_type(void)
{
    if (!g_sos_mutex) return SOS_TRIGGER_NONE;
    sos_trigger_type_t tr = SOS_TRIGGER_NONE;
    if (xSemaphoreTake(g_sos_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        tr = g_trigger_type;
        xSemaphoreGive(g_sos_mutex);
    }
    return tr;
}

uint8_t sos_get_countdown_remaining_sec(void)
{
    if (!g_sos_mutex) return 0;
    uint8_t rem = 0;
    if (xSemaphoreTake(g_sos_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        if (g_sos_state == SOS_STATE_FALL_CONFIRMATION_PENDING) {
            rem = (uint8_t)((g_countdown_timer_ms + 999) / 1000);
        }
        xSemaphoreGive(g_sos_mutex);
    }
    return rem;
}