#include "ui_ppg.h"

#include <stdbool.h>
#include <stdatomic.h>
#include <stdint.h>

#include "sensor_hub.h"
#include "ui_components.h"

#define PPG_RING_BUF_SIZE 100
#define PPG_LED_CURRENT_STEP 0x08
#define PPG_GRAPH_HALF_SPAN 42.0f

static lv_obj_t *lbl_heart_rate = NULL;
static lv_obj_t *lbl_spo2 = NULL;
static lv_obj_t *chart = NULL;
static lv_chart_series_t *chart_series = NULL;
static lv_obj_t *lbl_led_current = NULL;
static uint8_t led_current = 0xB4;
static float ppg_ac_envelope = 64.0f;
static bool ppg_gesture_seen;

static uint32_t ppg_ring[PPG_RING_BUF_SIZE];
static _Atomic uint32_t ppg_head = 0;
static _Atomic uint32_t ppg_tail = 0;

static float ppg_dc_baseline = 0.0f;
static bool ppg_dc_initialized = false;
static float ppg_ac_prev1 = 0.0f;
static float ppg_ac_prev2 = 0.0f;

static void update_led_current_label(void)
{
    if (lbl_led_current != NULL) {
        // Integer tenths avoid float formatting in the LVGL label update.
        uint32_t tenths_ma = (uint32_t)led_current * 2U;
        lv_label_set_text_fmt(lbl_led_current, "LED Current: %u.%u mA",
                              (unsigned int)(tenths_ma / 10U),
                              (unsigned int)(tenths_ma % 10U));
    }
}

static float median3(float a, float b, float c)
{
    if (a > b) {
        float tmp = a;
        a = b;
        b = tmp;
    }
    if (b > c) {
        float tmp = b;
        b = c;
        c = tmp;
    }
    if (a > b) {
        b = a;
    }
    return b;
}

static void ppg_led_button_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_PRESSED) {
        ppg_gesture_seen = false;
        return;
    }
    if (lv_event_get_code(event) != LV_EVENT_CLICKED || ppg_gesture_seen) {
        return;
    }

    int direction = (int)(intptr_t)lv_event_get_user_data(event);
    int next = (int)led_current + direction * PPG_LED_CURRENT_STEP;
    if (next < 0) next = 0;
    if (next > UINT8_MAX) next = UINT8_MAX;

    led_current = (uint8_t)next;
    sensor_hub_set_ppg_led_current(led_current);
    update_led_current_label();
}

static void ppg_gesture_guard_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_GESTURE) {
        ppg_gesture_seen = true;
    }
}

static void ppg_screen_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);

    if (code == LV_EVENT_SCREEN_LOADED) {
        uint32_t current_head =
            atomic_load_explicit(&ppg_head, memory_order_acquire);

        atomic_store_explicit(
            &ppg_tail, current_head, memory_order_release);

        ppg_dc_initialized = false;
        ppg_ac_envelope = 64.0f;
        ppg_ac_prev1 = 0.0f;
        ppg_ac_prev2 = 0.0f;

        if (chart != NULL && chart_series != NULL) {
            lv_chart_set_all_value(
                chart, chart_series, LV_CHART_POINT_NONE);
            lv_chart_refresh(chart);
        }

        sensor_hub_set_ppg_enabled(true);
    } else if (code == LV_EVENT_SCREEN_UNLOADED) {
        sensor_hub_set_ppg_enabled(false);
    }
}

static lv_obj_t *create_led_button(
    lv_obj_t *parent,
    const char *text,
    int direction)
{
    lv_obj_t *button = lv_btn_create(parent);
    // Match the 70 px action-button height used by the other screens.
    lv_obj_set_size(button, 136, 70);
    lv_obj_set_style_bg_color(button, lv_color_hex(0x30343A), LV_PART_MAIN);
    lv_obj_set_style_radius(button, 12, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(button, 0, LV_PART_MAIN);
    lv_obj_add_flag(button, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(button, ppg_led_button_cb, LV_EVENT_PRESSED,
                        (void *)(intptr_t)direction);
    lv_obj_add_event_cb(button, ppg_led_button_cb, LV_EVENT_CLICKED,
                        (void *)(intptr_t)direction);

    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, lv_color_white(), LV_PART_MAIN);
    lv_obj_center(label);
    return button;
}

lv_obj_t *ui_ppg_create(
    ui_event_cb_t gesture_back_callback)
{
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, lv_color_black(), LV_PART_MAIN);

    // Suppress LED-control clicks when the same contact is recognized as a swipe.
    lv_obj_add_event_cb(
        screen, ppg_gesture_guard_cb, LV_EVENT_GESTURE, NULL);
    if (gesture_back_callback != NULL) {
        lv_obj_add_event_cb(
            screen, gesture_back_callback, LV_EVENT_GESTURE, NULL);
    }
    lv_obj_add_event_cb(
        screen, ppg_screen_event_cb, LV_EVENT_ALL, NULL);

    ui_components_create_header_bar(screen, "OPTICAL PPG");

    lv_obj_t *card = lv_obj_create(screen);
    lv_obj_set_size(card, 344, 250);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 68);
    ui_components_apply_card_style(card);

    lbl_heart_rate = lv_label_create(card);
    lv_obj_set_width(lbl_heart_rate, 304);
    lv_label_set_text(lbl_heart_rate, "Heart Rate: -- BPM");
    lv_obj_set_style_text_color(
        lbl_heart_rate, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(lbl_heart_rate, LV_ALIGN_TOP_LEFT, 6, 8);

    lbl_spo2 = lv_label_create(card);
    lv_obj_set_width(lbl_spo2, 304);
    lv_label_set_text(lbl_spo2, "SpO2: -- %");
    lv_obj_set_style_text_color(
        lbl_spo2, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(lbl_spo2, LV_ALIGN_TOP_LEFT, 6, 60);

    lbl_led_current = lv_label_create(card);
    lv_obj_set_style_text_color(
        lbl_led_current, lv_color_hex(0xAEB4BC), LV_PART_MAIN);
    lv_obj_align(lbl_led_current, LV_ALIGN_TOP_LEFT, 6, 116);
    update_led_current_label();

    lv_obj_t *decrease_button = create_led_button(card, "-", -1);
    lv_obj_align(decrease_button, LV_ALIGN_TOP_LEFT, 6, 158);
    lv_obj_t *increase_button = create_led_button(card, "+", 1);
    lv_obj_align(increase_button, LV_ALIGN_TOP_RIGHT, -6, 158);

    chart = lv_chart_create(screen);
    lv_obj_set_size(chart, 344, 100);
    lv_obj_align(chart, LV_ALIGN_TOP_MID, 0, 328);
    lv_obj_set_style_bg_opa(chart, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(chart, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(chart, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(chart, 0, LV_PART_MAIN);

    lv_chart_set_type(chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(chart, 150);
    lv_chart_set_range(chart, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    lv_obj_set_style_size(chart, 0, LV_PART_INDICATOR);

    chart_series = lv_chart_add_series(
        chart, lv_color_hex(0x30D158), LV_CHART_AXIS_PRIMARY_Y);

    return screen;
}

void ui_ppg_ingest_batch(const ppg_batch_t *batch)
{
    if (batch == NULL || batch->count == 0 || !batch->read_success) {
        return;
    }

    uint32_t head =
        atomic_load_explicit(&ppg_head, memory_order_relaxed);
    uint32_t tail =
        atomic_load_explicit(&ppg_tail, memory_order_acquire);

    for (uint8_t i = 0; i < batch->count; i++) {
        uint32_t next_head = (head + 1) % PPG_RING_BUF_SIZE;

        if (next_head == tail) {
            break;
        }

        ppg_ring[head] = batch->samples[i].ir_cnt;
        head = next_head;
    }

    atomic_store_explicit(&ppg_head, head, memory_order_release);
}

void ui_ppg_discard_samples(void)
{
    uint32_t current_head =
        atomic_load_explicit(&ppg_head, memory_order_acquire);

    atomic_store_explicit(
        &ppg_tail, current_head, memory_order_release);
    ppg_dc_initialized = false;
    ppg_ac_envelope = 64.0f;
    ppg_ac_prev1 = 0.0f;
    ppg_ac_prev2 = 0.0f;
}

void ui_ppg_update_readings(const sensor_readings_t *readings)
{
    if (readings == NULL) {
        return;
    }

    if (lbl_heart_rate != NULL) {
        if (readings->heart_rate_valid) {
            lv_label_set_text_fmt(
                lbl_heart_rate,
                "Heart Rate: %u BPM",
                (unsigned int)readings->heart_rate_bpm);
        } else {
            lv_label_set_text(lbl_heart_rate, "Heart Rate: -- BPM");
        }
    }

    if (lbl_spo2 != NULL) {
        if (readings->spo2_valid) {
            lv_label_set_text_fmt(
                lbl_spo2,
                "SpO2: %u %%",
                (unsigned int)readings->spo2_percent);
        } else {
            lv_label_set_text(lbl_spo2, "SpO2: -- %");
        }
    }

    if (chart == NULL || chart_series == NULL) {
        return;
    }

    uint32_t head =
        atomic_load_explicit(&ppg_head, memory_order_acquire);
    uint32_t tail =
        atomic_load_explicit(&ppg_tail, memory_order_relaxed);

    while (tail != head) {
        uint32_t raw_ir = ppg_ring[tail];
        tail = (tail + 1) % PPG_RING_BUF_SIZE;

        if (!ppg_dc_initialized) {
            ppg_dc_baseline = (float)raw_ir;
            ppg_dc_initialized = true;
        } else {
            ppg_dc_baseline +=
                0.01f * ((float)raw_ir - ppg_dc_baseline);
        }

        float ac = (float)raw_ir - ppg_dc_baseline;
        float spike_filtered = median3(
            ppg_ac_prev2, ppg_ac_prev1, ac);
        ppg_ac_prev2 = ppg_ac_prev1;
        ppg_ac_prev1 = ac;

        // Reject isolated spikes before adaptive scaling makes them fill the chart.
        ac = spike_filtered;
        float magnitude = ac >= 0.0f ? ac : -ac;
        // Fast attack and slow release keep pulses visible as contact and LED drive change.
        float envelope_rate = magnitude > ppg_ac_envelope ? 0.20f : 0.01f;
        ppg_ac_envelope += envelope_rate * (magnitude - ppg_ac_envelope);
        if (ppg_ac_envelope < 1.0f) ppg_ac_envelope = 1.0f;
        int32_t value = 50 + (int32_t)(ac * PPG_GRAPH_HALF_SPAN /
                                      (ppg_ac_envelope * 1.15f));

        if (value < 0) {
            value = 0;
        } else if (value > 100) {
            value = 100;
        }

        lv_chart_set_next_value(
            chart, chart_series, (lv_coord_t)value);
    }

    atomic_store_explicit(&ppg_tail, tail, memory_order_release);
}
