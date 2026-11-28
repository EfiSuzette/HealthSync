#include "step_counter.h"

#include <math.h>
#include <stddef.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define EMA_ALPHA                    0.02f
#define STEP_PEAK_THRESHOLD          0.20f
#define STEP_MIN_INTERVAL_MS         300
#define STEP_MAX_INTERVAL_MS         2000
#define PEAK_WINDOW_SAMPLES          5
#define CADENCE_INTERVALS_TO_CONFIRM 3

static uint32_t g_step_count = 0;
static float g_gravity = 1.0f;

static float g_samples[PEAK_WINDOW_SAMPLES];
static TickType_t g_sample_times[PEAK_WINDOW_SAMPLES];
static size_t g_sample_count = 0;
static size_t g_next_sample = 0;

static bool g_have_last_peak = false;
static TickType_t g_last_peak_time = 0;
static uint8_t g_valid_intervals = 0;
static uint8_t g_pending_steps = 0;
static bool g_cadence_confirmed = false;

static portMUX_TYPE g_debug_mux = portMUX_INITIALIZER_UNLOCKED;
static step_counter_debug_t g_peak_debug = {0};

static void clear_detector_state(void)
{
    g_gravity = 1.0f;
    g_sample_count = 0;
    g_next_sample = 0;

    g_have_last_peak = false;
    g_last_peak_time = 0;
    g_valid_intervals = 0;
    g_pending_steps = 0;
    g_cadence_confirmed = false;

    taskENTER_CRITICAL(&g_debug_mux);
    g_peak_debug = (step_counter_debug_t){0};
    taskEXIT_CRITICAL(&g_debug_mux);
}

void step_counter_init(void)
{
    g_step_count = 0;
    clear_detector_state();
}

bool step_counter_process_sample(float ax, float ay, float az)
{
    const float magnitude = sqrtf(ax * ax + ay * ay + az * az);

    // Track the gravity component and remove it from the magnitude.
    g_gravity = (1.0f - EMA_ALPHA) * g_gravity + EMA_ALPHA * magnitude;
    const float ac_mag = magnitude - g_gravity;

    const TickType_t now = xTaskGetTickCount();

    g_samples[g_next_sample] = ac_mag;
    g_sample_times[g_next_sample] = now;
    g_next_sample = (g_next_sample + 1U) % PEAK_WINDOW_SAMPLES;

    if (g_sample_count < PEAK_WINDOW_SAMPLES) {
        g_sample_count++;
    }

    if (g_sample_count < PEAK_WINDOW_SAMPLES) {
        return false;
    }

    // The middle sample is the candidate peak, with two samples on each side.
    const size_t oldest = g_next_sample;
    const size_t candidate = (oldest + 2U) % PEAK_WINDOW_SAMPLES;
    const size_t newest =
        (oldest + PEAK_WINDOW_SAMPLES - 1U) % PEAK_WINDOW_SAMPLES;

    const float before_2 = g_samples[oldest];
    const float before_1 =
        g_samples[(oldest + 1U) % PEAK_WINDOW_SAMPLES];
    const float peak = g_samples[candidate];
    const float after_1 =
        g_samples[(oldest + 3U) % PEAK_WINDOW_SAMPLES];
    const float after_2 = g_samples[newest];

    const float valley = fminf(
        fminf(before_2, before_1),
        fminf(after_1, after_2));

    const float prominence = peak - valley;

    const bool is_local_max =
        peak > before_2 &&
        peak >= before_1 &&
        peak >= after_1 &&
        peak > after_2;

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
            prominence >= STEP_PEAK_THRESHOLD;
        taskEXIT_CRITICAL(&g_debug_mux);
    }

    // Same peak and prominence criteria as the pasted version.
    const bool is_local_peak =
        is_local_max && prominence >= STEP_PEAK_THRESHOLD;

    if (!is_local_peak) {
        return false;
    }

    const TickType_t peak_time = g_sample_times[candidate];

    if (!g_have_last_peak) {
        g_have_last_peak = true;
        g_last_peak_time = peak_time;
        g_pending_steps = 1;
        return false;
    }

    const TickType_t interval = peak_time - g_last_peak_time;
    const TickType_t min_interval = pdMS_TO_TICKS(STEP_MIN_INTERVAL_MS);
    const TickType_t max_interval = pdMS_TO_TICKS(STEP_MAX_INTERVAL_MS);

    if (interval < min_interval || interval > max_interval) {
        // Start a new possible cadence sequence from this peak.
        g_last_peak_time = peak_time;
        g_valid_intervals = 0;
        g_pending_steps = 1;
        g_cadence_confirmed = false;
        return false;
    }

    g_last_peak_time = peak_time;

    if (g_cadence_confirmed) {
        g_step_count++;
        return true;
    }

    g_valid_intervals++;
    g_pending_steps++;

    if (g_valid_intervals >= CADENCE_INTERVALS_TO_CONFIRM) {
        // Credit buffered peaks after three plausible intervals confirm cadence.
        g_step_count += g_pending_steps;
        g_pending_steps = 0;
        g_cadence_confirmed = true;
        return true;
    }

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