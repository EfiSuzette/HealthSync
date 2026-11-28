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

#define VARIANCE_BUF_SIZE       25
#define CMD_QUEUE_DEPTH         8
#define NOMINAL_SAMPLE_STEP_MS  20

// Fall detection tuning values; validate these with real device readings.
#define FALL_FREEFALL_THRESHOLD_G       0.50f   // Free-fall acceleration magnitude threshold (g)
#define FALL_FREEFALL_MIN_MS            60      // Minimum time below threshold to qualify as free fall (ms)
#define FALL_IMPACT_THRESHOLD_G         2.80f   // Acceleration magnitude required to qualify as impact (g)
#define FALL_IMPACT_WINDOW_MS           1000    // Maximum time after free fall to detect impact (ms)
#define FALL_ROTATION_THRESHOLD_DEG     45.0f   // Accumulated gyro rotation required after impact (degrees)
#define FALL_ROTATION_WINDOW_MS         1500    // Maximum time after impact to detect rotation (ms)
#define FALL_STILLNESS_GYRO_MAX_DPS     15.0f   // Maximum gyro magnitude considered still (degrees per second)
#define FALL_STILLNESS_VARIANCE_MAX     0.03f   // Maximum acceleration-magnitude variance considered still (g^2)
#define FALL_STILLNESS_DURATION_MS      5000   // Required continuous stillness duration after rotation (ms)
#define FALL_CANDIDATE_TIMEOUT_MS       60000   // Discard candidate if stillness is not reached within this time (ms)

// SOS state-machine timing and recovery values.
#define CONFIG_SOS_FALL_ASSESSMENT_MS         3000
#define CONFIG_SOS_FALL_RECOVERY_SUSTAINED_MS 1000
#define CONFIG_SOS_FALL_VARIANCE_THRESHOLD    0.15f
#define CONFIG_SOS_CONFIRMATION_COUNTDOWN_MS  15000

typedef enum {
    FALL_DETECTOR_WAITING_FOR_FREEFALL,
    FALL_DETECTOR_WAITING_FOR_IMPACT,
    FALL_DETECTOR_CHECKING_ROTATION,
    FALL_DETECTOR_CHECKING_STILLNESS
} fall_detector_phase_t;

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

static fall_detector_phase_t g_fall_phase =
    FALL_DETECTOR_WAITING_FOR_FREEFALL;
static uint32_t g_fall_phase_elapsed_ms = 0;
static uint32_t g_freefall_elapsed_ms = 0;
static uint32_t g_stillness_elapsed_ms = 0;
static float g_rotation_accumulated_deg = 0.0f;

static float calculate_accel_variance(
    float new_sample,
    bool *out_window_ready)
{
    g_accel_buf[g_buf_idx] = new_sample;
    g_buf_idx = (g_buf_idx + 1) % VARIANCE_BUF_SIZE;

    if (g_buf_idx == 0) {
        g_buf_filled = true;
    }

    if (!g_buf_filled) {
        if (out_window_ready) {
            *out_window_ready = false;
        }
        return 0.0f;
    }

    if (out_window_ready) {
        *out_window_ready = true;
    }

    float sum = 0.0f;
    for (uint8_t i = 0; i < VARIANCE_BUF_SIZE; i++) {
        sum += g_accel_buf[i];
    }

    float mean = sum / (float)VARIANCE_BUF_SIZE;
    float variance_sum = 0.0f;

    for (uint8_t i = 0; i < VARIANCE_BUF_SIZE; i++) {
        float diff = g_accel_buf[i] - mean;
        variance_sum += diff * diff;
    }

    return variance_sum / (float)VARIANCE_BUF_SIZE;
}

static void reset_variance_buffer_internal(void)
{
    memset(g_accel_buf, 0, sizeof(g_accel_buf));
    g_buf_idx = 0;
    g_buf_filled = false;
}

static void reset_fall_detector(void)
{
    g_fall_phase = FALL_DETECTOR_WAITING_FOR_FREEFALL;
    g_fall_phase_elapsed_ms = 0;
    g_freefall_elapsed_ms = 0;
    g_stillness_elapsed_ms = 0;
    g_rotation_accumulated_deg = 0.0f;
    reset_variance_buffer_internal();
}

static bool fall_detector_update(
    uint32_t elapsed_ms,
    float accel_mag,
    float gyro_mag,
    float accel_variance,
    bool variance_ready)
{
    switch (g_fall_phase) {
        case FALL_DETECTOR_WAITING_FOR_FREEFALL:
            if (accel_mag < FALL_FREEFALL_THRESHOLD_G) {
                g_freefall_elapsed_ms += elapsed_ms;

                if (g_freefall_elapsed_ms >= FALL_FREEFALL_MIN_MS) {
                    g_fall_phase = FALL_DETECTOR_WAITING_FOR_IMPACT;
                    g_fall_phase_elapsed_ms = 0;
                }
            } else {
                g_freefall_elapsed_ms = 0;
            }
            break;

        case FALL_DETECTOR_WAITING_FOR_IMPACT:
            g_fall_phase_elapsed_ms += elapsed_ms;

            if (accel_mag >= FALL_IMPACT_THRESHOLD_G) {
                g_fall_phase = FALL_DETECTOR_CHECKING_ROTATION;
                g_fall_phase_elapsed_ms = 0;
                g_rotation_accumulated_deg = 0.0f;
            } else if (g_fall_phase_elapsed_ms >= FALL_IMPACT_WINDOW_MS) {
                reset_fall_detector();
            }
            break;

        case FALL_DETECTOR_CHECKING_ROTATION:
            g_fall_phase_elapsed_ms += elapsed_ms;

            // Integrate gyro speed over time to estimate accumulated rotation.
            g_rotation_accumulated_deg +=
                gyro_mag * ((float)elapsed_ms / 1000.0f);

            if (g_rotation_accumulated_deg >= FALL_ROTATION_THRESHOLD_DEG) {
                g_fall_phase = FALL_DETECTOR_CHECKING_STILLNESS;
                g_fall_phase_elapsed_ms = 0;
                g_stillness_elapsed_ms = 0;
                reset_variance_buffer_internal();
            } else if (g_fall_phase_elapsed_ms >= FALL_ROTATION_WINDOW_MS) {
                reset_fall_detector();
            }
            break;

        case FALL_DETECTOR_CHECKING_STILLNESS:
            g_fall_phase_elapsed_ms += elapsed_ms;

            if (variance_ready &&
                accel_variance <= FALL_STILLNESS_VARIANCE_MAX &&
                gyro_mag <= FALL_STILLNESS_GYRO_MAX_DPS) {
                g_stillness_elapsed_ms += elapsed_ms;
            } else {
                g_stillness_elapsed_ms = 0;
            }

            if (g_stillness_elapsed_ms >= FALL_STILLNESS_DURATION_MS) {
                reset_fall_detector();
                return true;
            }

            if (g_fall_phase_elapsed_ms >= FALL_CANDIDATE_TIMEOUT_MS) {
                reset_fall_detector();
            }
            break;
    }

    return false;
}

static void apply_command_to_state_internal(sos_cmd_t cmd)
{
    switch (cmd) {
        case SOS_CMD_MANUAL_START:
            if (g_sos_state == SOS_STATE_IDLE) {
                reset_fall_detector();
                // The explicit SOS button press is the manual confirmation.
                g_sos_state = SOS_STATE_ACTIVE_LOCAL;
                g_trigger_type = SOS_TRIGGER_MANUAL;
                ESP_LOGW(TAG, "Manual SOS activated -> SOS_STATE_ACTIVE_LOCAL");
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
                ESP_LOGW(TAG, "Fall SOS confirmed -> SOS_STATE_ACTIVE_LOCAL");
            }
            break;

        case SOS_CMD_CANCEL:
            g_sos_state = SOS_STATE_IDLE;
            g_trigger_type = SOS_TRIGGER_NONE;
            g_assessment_timer_ms = 0;
            g_sustained_recovery_ms = 0;
            g_countdown_timer_ms = 0;
            reset_fall_detector();
            break;

        case SOS_CMD_NONE:
        default:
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
        vTaskDelayUntil(
            &scheduled_wake_tick,
            pdMS_TO_TICKS(NOMINAL_SAMPLE_STEP_MS));

        TickType_t current_tick = xTaskGetTickCount();
        uint32_t elapsed_wall_ms =
            (current_tick - last_exec_tick) * portTICK_PERIOD_MS;
        last_exec_tick = current_tick;

        if (elapsed_wall_ms == 0) {
            elapsed_wall_ms = NOMINAL_SAMPLE_STEP_MS;
        }

        sensor_hub_get_readings(&readings);

        bool sample_valid =
            isfinite(readings.accel_x) &&
            isfinite(readings.accel_y) &&
            isfinite(readings.accel_z) &&
            isfinite(readings.gyro_x) &&
            isfinite(readings.gyro_y) &&
            isfinite(readings.gyro_z) &&
            fabsf(readings.accel_x) <= 16.0f &&
            fabsf(readings.accel_y) <= 16.0f &&
            fabsf(readings.accel_z) <= 16.0f;

        float accel_mag = 1.0f;
        float gyro_mag = 0.0f;
        float variance = 0.0f;
        bool window_ready = false;

        if (sample_valid) {
            accel_mag = sqrtf(
                readings.accel_x * readings.accel_x +
                readings.accel_y * readings.accel_y +
                readings.accel_z * readings.accel_z);

            gyro_mag = sqrtf(
                readings.gyro_x * readings.gyro_x +
                readings.gyro_y * readings.gyro_y +
                readings.gyro_z * readings.gyro_z);

            variance = calculate_accel_variance(accel_mag, &window_ready);
        } else {
            reset_fall_detector();
        }

        if (xSemaphoreTake(g_sos_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
            uint32_t total_deadline_delta_ms =
                elapsed_wall_ms + g_unhandled_timer_ms;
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
                            fall_detector_update(
                                elapsed_wall_ms,
                                accel_mag,
                                gyro_mag,
                                variance,
                                window_ready)) {
                            g_sos_state = SOS_STATE_FALL_SUSPECTED;
                            g_trigger_type = SOS_TRIGGER_FALL_DETECTED;
                            g_assessment_timer_ms =
                                CONFIG_SOS_FALL_ASSESSMENT_MS;
                            g_sustained_recovery_ms = 0;
                            reset_variance_buffer_internal();

                            ESP_LOGW(
                                TAG,
                                "Fall sequence detected; starting assessment.");
                        }
                        break;

                    case SOS_STATE_MANUAL_CONFIRM_PENDING:
                        break;

                    case SOS_STATE_FALL_SUSPECTED:
                        if (sample_valid &&
                            window_ready &&
                            variance > CONFIG_SOS_FALL_VARIANCE_THRESHOLD) {
                            g_sustained_recovery_ms +=
                                NOMINAL_SAMPLE_STEP_MS;

                            if (g_sustained_recovery_ms >=
                                CONFIG_SOS_FALL_RECOVERY_SUSTAINED_MS) {
                                g_sos_state = SOS_STATE_IDLE;
                                g_trigger_type = SOS_TRIGGER_NONE;
                                g_assessment_timer_ms = 0;
                                g_sustained_recovery_ms = 0;
                                reset_fall_detector();

                                ESP_LOGI(
                                    TAG,
                                    "Recovery motion detected. Fall alert dismissed.");
                                break;
                            }
                        } else {
                            g_sustained_recovery_ms = 0;
                        }

                        if (g_assessment_timer_ms <=
                            total_deadline_delta_ms) {
                            g_assessment_timer_ms = 0;
                            g_countdown_timer_ms =
                                CONFIG_SOS_CONFIRMATION_COUNTDOWN_MS;
                            g_sos_state =
                                SOS_STATE_FALL_CONFIRMATION_PENDING;

                            ESP_LOGW(
                                TAG,
                                "Assessment ended. Starting SOS countdown.");
                        } else {
                            g_assessment_timer_ms -=
                                total_deadline_delta_ms;
                        }
                        break;

                    case SOS_STATE_FALL_CONFIRMATION_PENDING:
                        if (g_countdown_timer_ms <=
                            total_deadline_delta_ms) {
                            g_countdown_timer_ms = 0;
                            g_sos_state = SOS_STATE_ACTIVE_LOCAL;

                            ESP_LOGW(
                                TAG,
                                "SOS countdown expired -> LOCAL SOS ACTIVE");
                        } else {
                            g_countdown_timer_ms -=
                                total_deadline_delta_ms;
                        }
                        break;

                    case SOS_STATE_ACTIVE_LOCAL:
                    case SOS_STATE_UNINITIALIZED:
                    default:
                        break;
                }
            }

            sos_state_t current_state = g_sos_state;
            xSemaphoreGive(g_sos_mutex);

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
    reset_fall_detector();

    BaseType_t ret = xTaskCreate(
        sos_task,
        "sos_task",
        3072,
        NULL,
        4,
        &g_sos_task_handle);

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
    if (!g_sos_cmd_queue) {
        return ESP_ERR_INVALID_STATE;
    }

    return (xQueueSend(g_sos_cmd_queue, &cmd, 0) == pdTRUE)
        ? ESP_OK
        : ESP_ERR_TIMEOUT;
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
    if (!g_sos_mutex) {
        return SOS_STATE_UNINITIALIZED;
    }

    sos_state_t state = SOS_STATE_UNINITIALIZED;

    if (xSemaphoreTake(g_sos_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        state = g_sos_state;
        xSemaphoreGive(g_sos_mutex);
    }

    return state;
}

sos_trigger_type_t sos_get_trigger_type(void)
{
    if (!g_sos_mutex) {
        return SOS_TRIGGER_NONE;
    }

    sos_trigger_type_t trigger = SOS_TRIGGER_NONE;

    if (xSemaphoreTake(g_sos_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        trigger = g_trigger_type;
        xSemaphoreGive(g_sos_mutex);
    }

    return trigger;
}

uint8_t sos_get_countdown_remaining_sec(void)
{
    if (!g_sos_mutex) {
        return 0;
    }

    uint8_t remaining = 0;

    if (xSemaphoreTake(g_sos_mutex, pdMS_TO_TICKS(10)) == pdTRUE) {
        if (g_sos_state == SOS_STATE_FALL_CONFIRMATION_PENDING) {
            remaining =
                (uint8_t)((g_countdown_timer_ms + 999) / 1000);
        }

        xSemaphoreGive(g_sos_mutex);
    }

    return remaining;
}
