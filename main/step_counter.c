#include "step_counter.h"

#include <math.h>
#include <stddef.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "STEP_DBG";

#define EMA_ALPHA                    0.04f
#define AC_FILTER_ALPHA              0.30f
#define STEP_ACTIVE_MIN_PEAK_G       0.08f
#define STEP_ACTIVE_PEAK_THRESHOLD   0.11f
#define STEP_STEADY_MIN_PEAK_G       0.14f
#define STEP_STEADY_PEAK_THRESHOLD   0.20f
#define STEP_MIN_INTERVAL_MS         275
#define STEP_MAX_INTERVAL_MS         1100
#define PEAK_WINDOW_SAMPLES          11
#define GYRO_WRIST_FLICK_MAX_DPS     850.0f
#define GYRO_ACTIVE_SWING_MIN_DPS    60.0f
#define GYRO_ACTIVE_SWING_MAX_DPS    850.0f
#define GYRO_FLAT_STILL_MAX_DPS      5.0f
#define FLAT_ORIENTATION_AZ_MIN_G    0.72f
#define FLAT_ORIENTATION_AY_MAX_G    0.55f
#define FLAT_ORIENTATION_AX_MAX_G    0.55f
#define GYRO_TUMBLE_AXIS_MAX_DPS     2000.0f
#define CADENCE_INTERVAL_TOLERANCE   0.30f
#define CADENCE_MISSED_PEAK_MIN      1.75f
#define CADENCE_MISSED_PEAK_MAX      2.25f
#define CADENCE_ACTIVE_INTERVALS     4
#define CADENCE_STEADY_INTERVALS     6

static uint32_t g_step_count = 0;
static float g_gravity = 1.0f;
static float g_filtered_ac_mag = 0.0f;
static bool g_ac_filter_initialized = false;
static float g_ema_ax = 0.0f;
static float g_ema_ay = 0.0f;
static float g_ema_az = 0.0f;
static bool g_orientation_initialized = false;

static float g_samples[PEAK_WINDOW_SAMPLES];
static float g_gyro_magnitudes[PEAK_WINDOW_SAMPLES];
static float g_gyro_x_magnitudes[PEAK_WINDOW_SAMPLES];
static float g_gyro_y_magnitudes[PEAK_WINDOW_SAMPLES];
static TickType_t g_sample_times[PEAK_WINDOW_SAMPLES];
static size_t g_sample_count = 0;
static size_t g_next_sample = 0;

static bool g_have_last_peak = false;
static TickType_t g_last_peak_time = 0;
static uint32_t g_last_interval_ms = 0;
static uint8_t g_valid_intervals = 0;
static uint8_t g_pending_steps = 0;
static bool g_cadence_confirmed = false;
static bool g_missed_peak_grace_used = false;

static portMUX_TYPE g_debug_mux = portMUX_INITIALIZER_UNLOCKED;
static step_counter_debug_t g_peak_debug = {0};

static void clear_detector_state(void)
{
    g_gravity = 1.0f;
    g_filtered_ac_mag = 0.0f;
    g_ac_filter_initialized = false;
    g_ema_ax = 0.0f;
    g_ema_ay = 0.0f;
    g_ema_az = 0.0f;
    g_orientation_initialized = false;
    g_sample_count = 0;
    g_next_sample = 0;

    g_have_last_peak = false;
    g_last_peak_time = 0;
    g_last_interval_ms = 0;
    g_valid_intervals = 0;
    g_pending_steps = 0;
    g_cadence_confirmed = false;
    g_missed_peak_grace_used = false;

    taskENTER_CRITICAL(&g_debug_mux);
    g_peak_debug = (step_counter_debug_t){0};
    taskEXIT_CRITICAL(&g_debug_mux);
}

void step_counter_init(void)
{
    g_step_count = 0;
    clear_detector_state();
}

bool step_counter_process_sample(float ax, float ay, float az,
                                 float gx, float gy, float gz)
{
    const float magnitude = sqrtf(ax * ax + ay * ay + az * az);
    const float gyro_mag = sqrtf(gx * gx + gy * gy + gz * gz);

    // Track the gravity component and remove it from the magnitude.
    g_gravity = (1.0f - EMA_ALPHA) * g_gravity + EMA_ALPHA * magnitude;
    const float ac_mag = magnitude - g_gravity;
    // Smooth short hand-motion teeth before evaluating acceleration peaks.
    if (!g_ac_filter_initialized) {
        g_filtered_ac_mag = ac_mag;
        g_ac_filter_initialized = true;
    } else {
        g_filtered_ac_mag = AC_FILTER_ALPHA * ac_mag +
                            (1.0f - AC_FILTER_ALPHA) * g_filtered_ac_mag;
    }
    // Seed orientation filters from measured gravity to avoid startup bias.
    if (!g_orientation_initialized) {
        g_ema_ax = ax;
        g_ema_ay = ay;
        g_ema_az = az;
        g_orientation_initialized = true;
    } else {
        g_ema_ax = (1.0f - EMA_ALPHA) * g_ema_ax + EMA_ALPHA * ax;
        g_ema_ay = (1.0f - EMA_ALPHA) * g_ema_ay + EMA_ALPHA * ay;
        g_ema_az = (1.0f - EMA_ALPHA) * g_ema_az + EMA_ALPHA * az;
    }

    const TickType_t now = xTaskGetTickCount();

    g_samples[g_next_sample] = g_filtered_ac_mag;
    g_gyro_magnitudes[g_next_sample] = gyro_mag;
    g_gyro_x_magnitudes[g_next_sample] = fabsf(gx);
    g_gyro_y_magnitudes[g_next_sample] = fabsf(gy);
    g_sample_times[g_next_sample] = now;
    g_next_sample = (g_next_sample + 1U) % PEAK_WINDOW_SAMPLES;

    if (g_sample_count < PEAK_WINDOW_SAMPLES) {
        g_sample_count++;
    }

    if (g_sample_count < PEAK_WINDOW_SAMPLES) {
        return false;
    }

    // Use the center of the odd-sized window as the candidate acceleration peak.
    const size_t oldest = g_next_sample;
    const size_t candidate =
        (oldest + PEAK_WINDOW_SAMPLES / 2U) % PEAK_WINDOW_SAMPLES;
    const float peak = g_samples[candidate];
    float window_max_gyro = 0.0f;
    float window_max_gyro_x = 0.0f;
    float window_max_gyro_y = 0.0f;
    for (size_t i = 0; i < PEAK_WINDOW_SAMPLES; i++) {
        const size_t sample_index = (oldest + i) % PEAK_WINDOW_SAMPLES;
        const float sample_gyro = g_gyro_magnitudes[sample_index];
        if (sample_gyro > window_max_gyro) {
            window_max_gyro = sample_gyro;
        }
        if (g_gyro_x_magnitudes[sample_index] > window_max_gyro_x) {
            window_max_gyro_x = g_gyro_x_magnitudes[sample_index];
        }
        if (g_gyro_y_magnitudes[sample_index] > window_max_gyro_y) {
            window_max_gyro_y = g_gyro_y_magnitudes[sample_index];
        }
    }
    const bool active_arm_swing =
        window_max_gyro >= GYRO_ACTIVE_SWING_MIN_DPS &&
        window_max_gyro <= GYRO_ACTIVE_SWING_MAX_DPS;
    const float min_peak_g = active_arm_swing
        ? STEP_ACTIVE_MIN_PEAK_G
        : STEP_STEADY_MIN_PEAK_G;
    const float min_prominence_g = active_arm_swing
        ? STEP_ACTIVE_PEAK_THRESHOLD
        : STEP_STEADY_PEAK_THRESHOLD;
    float valley = peak;
    bool is_local_max = true;
    bool has_lower_neighbor = false;
    for (size_t i = 0; i < PEAK_WINDOW_SAMPLES; i++) {
        if (i == PEAK_WINDOW_SAMPLES / 2U) {
            continue;
        }

        const float sample = g_samples[(oldest + i) % PEAK_WINDOW_SAMPLES];
        if (sample > peak) {
            is_local_max = false;
        }
        if (sample < peak) {
            has_lower_neighbor = true;
        }
        if (sample < valley) {
            valley = sample;
        }
    }
    // Require a rising edge into the center so a flat plateau is counted once.
    const float previous =
        g_samples[(candidate + PEAK_WINDOW_SAMPLES - 1U) % PEAK_WINDOW_SAMPLES];
    is_local_max = is_local_max && has_lower_neighbor && peak > previous;

    const float prominence = peak - valley;

    // Save diagnostics for imu_monitor.c, including peaks below threshold.
    if (is_local_max) {
        taskENTER_CRITICAL(&g_debug_mux);
        g_peak_debug.sequence++;
        g_peak_debug.peak_time_ms = (uint32_t)(
            ((uint64_t)g_sample_times[candidate] * 1000ULL) /
            configTICK_RATE_HZ);
        g_peak_debug.peak_g = peak;
        g_peak_debug.valley_g = valley;
        g_peak_debug.prominence_g = prominence;
        g_peak_debug.passed_threshold =
            peak >= min_peak_g && prominence >= min_prominence_g;
        taskEXIT_CRITICAL(&g_debug_mux);
    }

    // Keep the existing acceleration peak and prominence requirements.
    const bool is_local_peak =
        is_local_max &&
        peak >= min_peak_g &&
        prominence >= min_prominence_g;

    if (!is_local_peak) {
        return false;
    }

    const TickType_t peak_time = g_sample_times[candidate];

    // Lock out a flat watch while allowing either X- or Y-dominant arm posture.
    if (fabsf(g_ema_az) > FLAT_ORIENTATION_AZ_MIN_G &&
        fabsf(g_ema_ay) < FLAT_ORIENTATION_AY_MAX_G &&
        fabsf(g_ema_ax) < FLAT_ORIENTATION_AX_MAX_G) {
        ESP_LOGD(TAG,
                 "reject orientation: ema_ax=%.3f ema_ay=%.3f ema_az=%.3f peak=%.3f prominence=%.3f",
                 g_ema_ax, g_ema_ay, g_ema_az, peak, prominence);
        g_have_last_peak = false;
        g_last_peak_time = 0;
        g_last_interval_ms = 0;
        g_valid_intervals = 0;
        g_pending_steps = 0;
        g_cadence_confirmed = false;
        g_missed_peak_grace_used = false;
        return false;
    }

    // Large X/Y rotation spikes indicate tumbling or wrist twisting.
    if (window_max_gyro_x > GYRO_TUMBLE_AXIS_MAX_DPS ||
        window_max_gyro_y > GYRO_TUMBLE_AXIS_MAX_DPS) {
        ESP_LOGD(TAG,
                 "reject tumble: window_max_gyro=%.2f max_gx=%.2f max_gy=%.2f",
                 window_max_gyro, window_max_gyro_x, window_max_gyro_y);
        g_have_last_peak = false;
        g_last_peak_time = 0;
        g_last_interval_ms = 0;
        g_valid_intervals = 0;
        g_pending_steps = 0;
        g_cadence_confirmed = false;
        g_missed_peak_grace_used = false;
        return false;
    }

    // Clear cadence only when the whole candidate window is nearly motionless.
    if (window_max_gyro < GYRO_FLAT_STILL_MAX_DPS) {
        ESP_LOGD(TAG, "reset stillness: window_max_gyro=%.2f",
                 window_max_gyro);
        g_have_last_peak = false;
        g_last_peak_time = 0;
        g_last_interval_ms = 0;
        g_valid_intervals = 0;
        g_pending_steps = 0;
        g_cadence_confirmed = false;
        g_missed_peak_grace_used = false;
        return false;
    }

    // Reject sharp wrist flicks before they can extend or confirm cadence.
    if (window_max_gyro > GYRO_WRIST_FLICK_MAX_DPS) {
        ESP_LOGD(TAG,
                 "reject flick: window_max_gyro=%.2f max_gx=%.2f max_gy=%.2f",
                 window_max_gyro, window_max_gyro_x, window_max_gyro_y);
        g_have_last_peak = false;
        g_last_peak_time = 0;
        g_last_interval_ms = 0;
        g_valid_intervals = 0;
        g_pending_steps = 0;
        g_cadence_confirmed = false;
        g_missed_peak_grace_used = false;
        return false;
    }

    const uint8_t required_intervals =
        (window_max_gyro >= GYRO_ACTIVE_SWING_MIN_DPS &&
         window_max_gyro <= GYRO_ACTIVE_SWING_MAX_DPS)
            ? CADENCE_ACTIVE_INTERVALS
            : CADENCE_STEADY_INTERVALS;

    if (!g_have_last_peak) {
        g_have_last_peak = true;
        g_last_peak_time = peak_time;
        g_last_interval_ms = 0;
        // Buffer the anchor so it is credited when cadence is confirmed.
        g_pending_steps = 1;
        g_missed_peak_grace_used = false;
        ESP_LOGD(TAG,
                 "accept anchor: peak=%.3f prominence=%.3f window_max_gyro=%.2f interval_ms=0 cadence=%u/%u",
                 peak, prominence, window_max_gyro,
                 (unsigned)g_valid_intervals, (unsigned)required_intervals);
        return false;
    }

    const TickType_t interval = peak_time - g_last_peak_time;
    const uint32_t interval_ms = (uint32_t)(
        ((uint64_t)interval * 1000ULL) / configTICK_RATE_HZ);
    const TickType_t min_interval = pdMS_TO_TICKS(STEP_MIN_INTERVAL_MS);
    const TickType_t max_interval = pdMS_TO_TICKS(STEP_MAX_INTERVAL_MS);

    if (interval < min_interval) {
        ESP_LOGD(TAG,
                 "reject short interval ripple: interval_ms=%lu minimum_ms=%u; cadence retained",
                 (unsigned long)interval_ms,
                 (unsigned)STEP_MIN_INTERVAL_MS);
        return false;
    }

    if (interval > max_interval) {
        ESP_LOGD(TAG,
                 "reset interval range: interval_ms=%lu maximum_ms=%u",
                 (unsigned long)interval_ms,
                 (unsigned)STEP_MAX_INTERVAL_MS);
        // Start a new possible cadence sequence from this peak.
        g_last_peak_time = peak_time;
        g_last_interval_ms = 0;
        g_valid_intervals = 0;
        g_pending_steps = 1;
        g_cadence_confirmed = false;
        g_missed_peak_grace_used = false;
        return false;
    }

    bool missed_peak_grace = false;

    // Allow one missed opposite-leg peak without discarding established cadence.
    if (!g_cadence_confirmed && g_valid_intervals > 0) {
        const float previous_interval_ms = (float)g_last_interval_ms;
        const float interval_ratio =
            (float)interval_ms / previous_interval_ms;

        if (interval_ratio >= CADENCE_MISSED_PEAK_MIN &&
            interval_ratio <= CADENCE_MISSED_PEAK_MAX) {
            if (g_missed_peak_grace_used) {
                ESP_LOGD(TAG,
                         "reset consecutive missed peaks: interval_ms=%lu previous_ms=%lu",
                         (unsigned long)interval_ms,
                         (unsigned long)g_last_interval_ms);
                // Start a fresh cadence anchor after a second consecutive skip.
                g_last_peak_time = peak_time;
                g_last_interval_ms = 0;
                g_valid_intervals = 0;
                g_pending_steps = 1;
                g_cadence_confirmed = false;
                g_missed_peak_grace_used = false;
                return false;
            }
            g_valid_intervals++;
            g_pending_steps++;
            missed_peak_grace = true;
            g_missed_peak_grace_used = true;
        } else if (interval_ratio <
                       (1.0f - CADENCE_INTERVAL_TOLERANCE) ||
                   interval_ratio >
                       (1.0f + CADENCE_INTERVAL_TOLERANCE)) {
            ESP_LOGD(TAG,
                     "reset interval consistency: interval_ms=%lu previous_ms=%lu tolerance=+/-%.0f%%",
                     (unsigned long)interval_ms,
                     (unsigned long)g_last_interval_ms,
                     CADENCE_INTERVAL_TOLERANCE * 100.0f);
            // Restart from this peak so erratic motion cannot unlock counting.
            g_last_peak_time = peak_time;
            g_last_interval_ms = 0;
            g_valid_intervals = 0;
            g_pending_steps = 1;
            g_cadence_confirmed = false;
            g_missed_peak_grace_used = false;
            return false;
        } else {
            // A normal interval ends the one-consecutive-miss grace period.
            g_missed_peak_grace_used = false;
        }
    }

    g_last_peak_time = peak_time;

    if (g_cadence_confirmed) {
        g_step_count++;
        ESP_LOGD(TAG,
                 "accept peak: peak=%.3f prominence=%.3f window_max_gyro=%.2f interval_ms=%lu cadence=%u/%u confirmed=yes",
                 peak, prominence, window_max_gyro, (unsigned long)interval_ms,
                 (unsigned)g_valid_intervals, (unsigned)required_intervals);
        return true;
    }

    if (!missed_peak_grace) {
        g_last_interval_ms = interval_ms;
        g_valid_intervals++;
        g_pending_steps++;
    }

    if (g_valid_intervals >= required_intervals) {
        // Credit buffered peaks after gyro-selected cadence confirmation.
        g_step_count += g_pending_steps;
        g_pending_steps = 0;
        g_cadence_confirmed = true;
        ESP_LOGD(TAG,
                 "accept peak: peak=%.3f prominence=%.3f window_max_gyro=%.2f interval_ms=%lu cadence=%u/%u confirmed=yes",
                 peak, prominence, window_max_gyro, (unsigned long)interval_ms,
                 (unsigned)g_valid_intervals, (unsigned)required_intervals);
        return true;
    }

    ESP_LOGD(TAG,
             "accept candidate: peak=%.3f prominence=%.3f window_max_gyro=%.2f interval_ms=%lu cadence=%u/%u",
             peak, prominence, window_max_gyro, (unsigned long)interval_ms,
             (unsigned)g_valid_intervals, (unsigned)required_intervals);
    return false;
}

uint32_t step_counter_get_count(void)
{
    return g_step_count;
}

void step_counter_reset_count(void)
{
    g_step_count = 0;
    clear_detector_state();
}

bool step_counter_get_debug_info(step_counter_debug_t *out)
{
    if (out == NULL) {
        return false;
    }

    taskENTER_CRITICAL(&g_debug_mux);
    *out = g_peak_debug;
    taskEXIT_CRITICAL(&g_debug_mux);

    return true;
}
