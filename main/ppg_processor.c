#include "ppg_processor.h"

#include <math.h>
#include <stddef.h>
#include <string.h>
#include "esp_timer.h"

#define PPG_SAMPLE_RATE_HZ       100
#define HR_WINDOW_SAMPLES        500  // 5 seconds
#define HR_UPDATE_INTERVAL       100  // Update every 1 second
#define HR_MIN_INTERVAL_SAMPLES  50   // 120 BPM maximum
#define HR_MAX_INTERVAL_SAMPLES  150  // 40 BPM minimum
#define HR_FILTER_TAPS           5
#define HR_MIN_PEAK_PROMINENCE   0.35f
#define HR_INTERVAL_TOLERANCE    0.20f
#define SPO2_MIN_RATIO           0.4f
#define SPO2_MAX_RATIO           1.5f
#define SPO2_MIN_AC_DC_RATIO     0.0001f
#define SPO2_RATIO_HISTORY_SIZE  16
#define SPO2_RATIO_HISTORY_MIN   5
#define SPO2_RATIO_HISTORY_US    15000000LL
#define PPG_ADC_MAX              0x3FFFFu
#define PPG_ADC_CLIP_MARGIN      1024u

static float g_ir_baseline = 0.0f;
static bool g_ir_filter_initialized = false;
static float g_hr_filter_history[HR_FILTER_TAPS] = {0};
static uint8_t g_hr_filter_index = 0;

static float g_hr_samples[HR_WINDOW_SAMPLES];
static float g_red_samples[HR_WINDOW_SAMPLES];
static float g_ir_raw_samples[HR_WINDOW_SAMPLES];

static uint32_t g_hr_sample_count = 0;
static uint32_t g_hr_write_index = 0;
static uint32_t g_spo2_write_index = 0;
static uint32_t g_hr_last_update = 0;
static uint32_t g_hr_last_valid_sample = 0;
static int64_t g_spo2_last_valid_time_us = 0;

static float g_hr_smoothed = 0.0f;
static uint16_t g_hr_bpm = 0;
static bool g_hr_valid = false;
static ppg_hr_diagnostics_t g_hr_diagnostics = {0};

static float g_spo2_smoothed = 0.0f;
static uint8_t g_spo2_percent = 0;
static bool g_spo2_valid = false;
// A bounded ratio history reduces the effect of one noisy five-second window.
static float g_spo2_ratio_history[SPO2_RATIO_HISTORY_SIZE];
static int64_t g_spo2_ratio_time_history[SPO2_RATIO_HISTORY_SIZE];
static size_t g_spo2_ratio_history_count = 0;
static ppg_spo2_diagnostics_t g_spo2_diagnostics = {
    .reason = PPG_SPO2_DIAG_WAITING,
};

static float median5(const float input[HR_FILTER_TAPS])
{
    float sorted[HR_FILTER_TAPS];
    memcpy(sorted, input, sizeof(sorted));

    for (size_t i = 1; i < HR_FILTER_TAPS; i++) {
        float value = sorted[i];
        size_t j = i;
        while (j > 0 && sorted[j - 1] > value) {
            sorted[j] = sorted[j - 1];
            j--;
        }
        sorted[j] = value;
    }

    return sorted[HR_FILTER_TAPS / 2];
}

static float median_intervals(const uint16_t *intervals, size_t count)
{
    uint16_t sorted[HR_WINDOW_SAMPLES / HR_MIN_INTERVAL_SAMPLES];
    memcpy(sorted, intervals, count * sizeof(sorted[0]));

    for (size_t i = 1; i < count; i++) {
        uint16_t value = sorted[i];
        size_t j = i;
        while (j > 0 && sorted[j - 1] > value) {
            sorted[j] = sorted[j - 1];
            j--;
        }
        sorted[j] = value;
    }

    if (count & 1U) return sorted[count / 2];
    return 0.5f * (sorted[count / 2 - 1] + sorted[count / 2]);
}

static float median_spo2_ratio(void)
{
    float sorted[SPO2_RATIO_HISTORY_SIZE];
    memcpy(sorted, g_spo2_ratio_history,
           g_spo2_ratio_history_count * sizeof(sorted[0]));

    for (size_t i = 1; i < g_spo2_ratio_history_count; i++) {
        float value = sorted[i];
        size_t j = i;
        while (j > 0 && sorted[j - 1] > value) {
            sorted[j] = sorted[j - 1];
            j--;
        }
        sorted[j] = value;
    }

    size_t middle = g_spo2_ratio_history_count / 2;
    if (g_spo2_ratio_history_count & 1U) {
        return sorted[middle];
    }
    return 0.5f * (sorted[middle - 1] + sorted[middle]);
}

static void prune_spo2_ratio_history(int64_t now_us)
{
    size_t kept = 0;
    for (size_t i = 0; i < g_spo2_ratio_history_count; i++) {
        if (now_us - g_spo2_ratio_time_history[i] <= SPO2_RATIO_HISTORY_US) {
            g_spo2_ratio_history[kept] = g_spo2_ratio_history[i];
            g_spo2_ratio_time_history[kept] =
                g_spo2_ratio_time_history[i];
            kept++;
        }
    }
    g_spo2_ratio_history_count = kept;
}

static void add_spo2_ratio_candidate(float ratio, int64_t now_us)
{
    prune_spo2_ratio_history(now_us);

    if (g_spo2_ratio_history_count == SPO2_RATIO_HISTORY_SIZE) {
        memmove(&g_spo2_ratio_history[0], &g_spo2_ratio_history[1],
                (SPO2_RATIO_HISTORY_SIZE - 1) *
                    sizeof(g_spo2_ratio_history[0]));
        memmove(&g_spo2_ratio_time_history[0],
                &g_spo2_ratio_time_history[1],
                (SPO2_RATIO_HISTORY_SIZE - 1) *
                    sizeof(g_spo2_ratio_time_history[0]));
        g_spo2_ratio_history_count--;
    }

    g_spo2_ratio_history[g_spo2_ratio_history_count] = ratio;
    g_spo2_ratio_time_history[g_spo2_ratio_history_count] = now_us;
    g_spo2_ratio_history_count++;
}

static float detrended_rms(const float *samples, float dc)
{
    float covariance = 0.0f;
    float time_variance = 0.0f;
    const float center = (HR_WINDOW_SAMPLES - 1) * 0.5f;

    for (size_t i = 0; i < HR_WINDOW_SAMPLES; i++) {
        float centered_time = (float)i - center;
        size_t index = (g_spo2_write_index + i) % HR_WINDOW_SAMPLES;
        covariance += centered_time * (samples[index] - dc);
        time_variance += centered_time * centered_time;
    }

    float slope = covariance / time_variance;
    float energy = 0.0f;
    for (size_t i = 0; i < HR_WINDOW_SAMPLES; i++) {
        float centered_time = (float)i - center;
        size_t index = (g_spo2_write_index + i) % HR_WINDOW_SAMPLES;
        float residual = samples[index] - dc - slope * centered_time;
        energy += residual * residual;
    }

    return sqrtf(energy / HR_WINDOW_SAMPLES);
}

static bool spo2_window_has_usable_signal(void)
{
    for (size_t i = 0; i < HR_WINDOW_SAMPLES; i++) {
        if (g_red_samples[i] <= PPG_ADC_CLIP_MARGIN ||
            g_ir_raw_samples[i] <= PPG_ADC_CLIP_MARGIN ||
            g_red_samples[i] >= PPG_ADC_MAX - PPG_ADC_CLIP_MARGIN ||
            g_ir_raw_samples[i] >= PPG_ADC_MAX - PPG_ADC_CLIP_MARGIN) {
            return false;
        }
    }

    return true;
}

static bool estimate_hr_from_peaks(
    float *bpm_out,
    ppg_hr_diagnostics_t *diagnostics)
{
    float minimum = g_hr_samples[g_hr_write_index];
    float maximum = minimum;
    for (size_t i = 1; i < HR_WINDOW_SAMPLES; i++) {
        float sample = g_hr_samples[
            (g_hr_write_index + i) % HR_WINDOW_SAMPLES];
        if (sample < minimum) minimum = sample;
        if (sample > maximum) maximum = sample;
    }

    float prominence = (maximum - minimum) * HR_MIN_PEAK_PROMINENCE;
    if (prominence <= 0.0f) return false;

    uint16_t peak_indices[HR_WINDOW_SAMPLES / HR_MIN_INTERVAL_SAMPLES + 1];
    size_t peak_count = 0;
    float valley = g_hr_samples[g_hr_write_index];
    float peak = valley;
    uint16_t peak_index = 0;
    bool tracking_rise = false;

    for (size_t i = 1; i + 1 < HR_WINDOW_SAMPLES; i++) {
        float sample = g_hr_samples[
            (g_hr_write_index + i) % HR_WINDOW_SAMPLES];
        if (!tracking_rise) {
            if (sample < valley) valley = sample;
            if (sample - valley >= prominence) {
                tracking_rise = true;
                peak = sample;
                peak_index = (uint16_t)i;
            }
        } else {
            if (sample > peak) {
                peak = sample;
                peak_index = (uint16_t)i;
            }
            if (peak - sample >= prominence * 0.5f) {
                if (peak_count < sizeof(peak_indices) /
                                 sizeof(peak_indices[0])) {
                    peak_indices[peak_count++] = peak_index;
                }
                tracking_rise = false;
                valley = sample;
            }
        }
    }

    uint16_t intervals[HR_WINDOW_SAMPLES / HR_MIN_INTERVAL_SAMPLES];
    size_t interval_count = 0;
    for (size_t i = 1; i < peak_count; i++) {
        uint16_t interval = peak_indices[i] - peak_indices[i - 1];
        if (interval >= HR_MIN_INTERVAL_SAMPLES &&
            interval <= HR_MAX_INTERVAL_SAMPLES &&
            interval_count < sizeof(intervals) / sizeof(intervals[0])) {
            intervals[interval_count++] = interval;
        }
    }

    // Keep the latest window's peak and interval data for the serial monitor.
    diagnostics->peak_count = (uint8_t)peak_count;
    diagnostics->interval_count = (uint8_t)interval_count;
    for (size_t i = 0; i < interval_count; i++) {
        diagnostics->intervals[i] = (uint8_t)intervals[i];
    }
    if (interval_count < 2) return false;

    float typical_interval = median_intervals(intervals, interval_count);
    diagnostics->median_interval_samples_x10 =
        (uint16_t)(typical_interval * 10.0f + 0.5f);
    float tolerance = fmaxf(8.0f, typical_interval * HR_INTERVAL_TOLERANCE);
    float interval_sum = 0.0f;
    size_t consistent_count = 0;
    for (size_t i = 0; i < interval_count; i++) {
        if (fabsf(intervals[i] - typical_interval) <= tolerance) {
            interval_sum += intervals[i];
            consistent_count++;
        }
    }
    diagnostics->consistent_interval_count = (uint8_t)consistent_count;
    if (consistent_count < 2) return false;

    float mean_interval = interval_sum / consistent_count;
    *bpm_out = (60.0f * PPG_SAMPLE_RATE_HZ) / mean_interval;
    diagnostics->window_bpm_x10 = (uint16_t)(*bpm_out * 10.0f + 0.5f);
    return true;
}

void ppg_processor_reset(void)
{
    memset(g_hr_samples, 0, sizeof(g_hr_samples));
    memset(g_red_samples, 0, sizeof(g_red_samples));
    memset(g_ir_raw_samples, 0, sizeof(g_ir_raw_samples));

    g_ir_baseline = 0.0f;
    g_ir_filter_initialized = false;
    memset(g_hr_filter_history, 0, sizeof(g_hr_filter_history));
    g_hr_filter_index = 0;

    g_hr_sample_count = 0;
    g_hr_write_index = 0;
    g_spo2_write_index = 0;
    g_hr_last_update = 0;
    g_hr_last_valid_sample = 0;
    g_spo2_last_valid_time_us = 0;

    g_hr_smoothed = 0.0f;
    g_hr_bpm = 0;
    g_hr_valid = false;
    memset(&g_hr_diagnostics, 0, sizeof(g_hr_diagnostics));

    g_spo2_smoothed = 0.0f;
    g_spo2_percent = 0;
    g_spo2_valid = false;
    g_spo2_ratio_history_count = 0;
    memset(&g_spo2_diagnostics, 0, sizeof(g_spo2_diagnostics));
    g_spo2_diagnostics.reason = PPG_SPO2_DIAG_WAITING;
}

void ppg_processor_process_sample(uint32_t red_raw, uint32_t ir_raw)
{
    float red = (float)red_raw;
    float ir = (float)ir_raw;

    g_hr_sample_count++;

    // Store paired raw samples for SpO2.
    g_red_samples[g_spo2_write_index] = red;
    g_ir_raw_samples[g_spo2_write_index] = ir;

    g_spo2_write_index =
        (g_spo2_write_index + 1) % HR_WINDOW_SAMPLES;

    if (!g_ir_filter_initialized) {
        g_ir_baseline = ir;
        g_ir_filter_initialized = true;
        // Write the baseline sample too so the first HR window has 500 entries.
    } else {
        g_ir_baseline += 0.01f * (ir - g_ir_baseline);
    }

    g_hr_filter_history[g_hr_filter_index] = ir - g_ir_baseline;
    g_hr_filter_index = (g_hr_filter_index + 1) % HR_FILTER_TAPS;
    g_hr_samples[g_hr_write_index] = median5(g_hr_filter_history);

    g_hr_write_index =
        (g_hr_write_index + 1) % HR_WINDOW_SAMPLES;

    // Wait for a complete 5-second window.
    if (g_hr_sample_count < HR_WINDOW_SAMPLES) {
        return;
    }

    // Update HR and SpO2 once per second.
    if (g_hr_sample_count - g_hr_last_update < HR_UPDATE_INTERVAL) {
        return;
    }

    g_hr_last_update = g_hr_sample_count;

    // Prominent peaks reject small ripples; repeated intervals reject isolated spikes.
    memset(&g_hr_diagnostics, 0, sizeof(g_hr_diagnostics));
    float bpm;
    if (estimate_hr_from_peaks(&bpm, &g_hr_diagnostics)) {

        if (g_hr_smoothed == 0.0f) {
            g_hr_smoothed = bpm;
        } else {
            g_hr_smoothed = 0.7f * g_hr_smoothed + 0.3f * bpm;
        }

        g_hr_bpm = (uint16_t)(g_hr_smoothed + 0.5f);
        g_hr_valid = true;
        g_hr_last_valid_sample = g_hr_sample_count;
    }

    if (g_hr_valid &&
        (g_hr_sample_count - g_hr_last_valid_sample) >
            (2 * PPG_SAMPLE_RATE_HZ)) {

        g_hr_valid = false;
        g_hr_bpm = 0;
        g_hr_smoothed = 0.0f;
    }

    // --- SpO2 calculation ---
    float red_dc = 0.0f;
    float ir_dc = 0.0f;

    for (size_t i = 0; i < HR_WINDOW_SAMPLES; i++) {
        red_dc += g_red_samples[i];
        ir_dc += g_ir_raw_samples[i];
    }

    red_dc /= HR_WINDOW_SAMPLES;
    ir_dc /= HR_WINDOW_SAMPLES;

    g_spo2_diagnostics.red_dc = (uint32_t)(red_dc + 0.5f);
    g_spo2_diagnostics.ir_dc = (uint32_t)(ir_dc + 0.5f);
    g_spo2_diagnostics.red_acdc_ppm = 0;
    g_spo2_diagnostics.ir_acdc_ppm = 0;
    g_spo2_diagnostics.ratio_x10000 = 0;
    g_spo2_diagnostics.median_ratio_x10000 = 0;
    g_spo2_diagnostics.reason = PPG_SPO2_DIAG_NO_DC;
    int64_t now_us = esp_timer_get_time();
    prune_spo2_ratio_history(now_us);
    if (g_spo2_ratio_history_count >= SPO2_RATIO_HISTORY_MIN) {
        g_spo2_diagnostics.median_ratio_x10000 =
            (uint32_t)(median_spo2_ratio() * 10000.0f + 0.5f);
    }

    if (red_dc > 0.0f && ir_dc > 0.0f) {
        // Remove slow linear drift so it does not inflate the pulse AC estimate.
        float red_rms = detrended_rms(g_red_samples, red_dc);
        float ir_rms = detrended_rms(g_ir_raw_samples, ir_dc);
        float red_acdc = red_rms / red_dc;
        float ir_acdc = ir_rms / ir_dc;

        g_spo2_diagnostics.red_acdc_ppm =
            (uint32_t)(red_acdc * 1000000.0f + 0.5f);
        g_spo2_diagnostics.ir_acdc_ppm =
            (uint32_t)(ir_acdc * 1000000.0f + 0.5f);

        if (!spo2_window_has_usable_signal()) {
            g_spo2_diagnostics.reason = PPG_SPO2_DIAG_CLIPPED;
        } else if (red_acdc < SPO2_MIN_AC_DC_RATIO ||
                   ir_acdc < SPO2_MIN_AC_DC_RATIO) {
            g_spo2_diagnostics.reason = PPG_SPO2_DIAG_WEAK_PULSE;
        } else {
            float ratio = red_acdc / ir_acdc;
            g_spo2_diagnostics.ratio_x10000 =
                (uint32_t)(ratio * 10000.0f + 0.5f);

            if (ratio < SPO2_MIN_RATIO || ratio > SPO2_MAX_RATIO) {
                g_spo2_diagnostics.reason = PPG_SPO2_DIAG_RATIO_RANGE;
            } else {
                // Experimental approximation; requires calibration.
                float spo2 =
                    -45.060f * ratio * ratio
                    + 30.354f * ratio
                    + 94.845f;

                if (spo2 < 70.0f || spo2 > 100.0f) {
                    g_spo2_diagnostics.reason = PPG_SPO2_DIAG_RESULT_RANGE;
                } else {
                    add_spo2_ratio_candidate(ratio, now_us);

                    if (g_spo2_ratio_history_count < SPO2_RATIO_HISTORY_MIN) {
                        g_spo2_diagnostics.reason =
                            PPG_SPO2_DIAG_COLLECTING;
                    } else {
                        float median_ratio = median_spo2_ratio();
                        g_spo2_diagnostics.median_ratio_x10000 =
                            (uint32_t)(median_ratio * 10000.0f + 0.5f);
                        float robust_spo2 =
                            -45.060f * median_ratio * median_ratio
                            + 30.354f * median_ratio
                            + 94.845f;

                        if (robust_spo2 < 70.0f || robust_spo2 > 100.0f) {
                            g_spo2_diagnostics.reason =
                                PPG_SPO2_DIAG_RESULT_RANGE;
                        } else {
                            if (g_spo2_smoothed == 0.0f) {
                                g_spo2_smoothed = robust_spo2;
                            } else {
                                g_spo2_smoothed =
                                    0.7f * g_spo2_smoothed +
                                    0.3f * robust_spo2;
                            }

                            g_spo2_percent =
                                (uint8_t)(g_spo2_smoothed + 0.5f);
                            g_spo2_valid = true;
                            g_spo2_last_valid_time_us = now_us;
                            g_spo2_diagnostics.reason = PPG_SPO2_DIAG_ACCEPTED;
                        }
                    }
                }
            }
        }
    }

    ppg_processor_check_timeouts();
}

void ppg_processor_get_hr(uint16_t *bpm, bool *valid)
{
    if (bpm) {
        *bpm = g_hr_bpm;
    }

    if (valid) {
        *valid = g_hr_valid;
    }
}

void ppg_processor_get_spo2(uint8_t *percent, bool *valid)
{
    if (percent) {
        *percent = g_spo2_percent;
    }

    if (valid) {
        *valid = g_spo2_valid;
    }
}

void ppg_processor_check_timeouts(void)
{
    // Use wall time so validity expires even when FIFO sampling stalls.
    prune_spo2_ratio_history(esp_timer_get_time());
    if (g_spo2_valid && g_spo2_last_valid_time_us > 0 &&
        (esp_timer_get_time() - g_spo2_last_valid_time_us) > 2000000LL) {
        g_spo2_valid = false;
        g_spo2_percent = 0;
        g_spo2_smoothed = 0.0f;
    }
}

void ppg_processor_get_spo2_diagnostics(ppg_spo2_diagnostics_t *diagnostics)
{
    if (diagnostics != NULL) {
        *diagnostics = g_spo2_diagnostics;
    }
}

void ppg_processor_get_hr_diagnostics(ppg_hr_diagnostics_t *diagnostics)
{
    if (diagnostics != NULL) {
        *diagnostics = g_hr_diagnostics;
    }
}
