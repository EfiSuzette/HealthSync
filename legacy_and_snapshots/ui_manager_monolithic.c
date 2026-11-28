#include "ui_manager.h"
#include "sos_manager.h"
#include "lvgl.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_touch.h"
#include "esp_lcd_touch_cst816s.h"
#include "bsp/esp32_s3_touch_amoled_1_8.h"

#include "ble_telemetry.h"
#include "sensor_hub.h"

#include <stdatomic.h>
#include <stdio.h>
#include <math.h>

static const char *TAG = "UI_MANAGER";

// Vertical offset shared by the dashboard and sub-screen header bars.
#define HEADER_TOP_OFFSET 15

// Display resolution definitions for target AMOLED hardware
#define DISP_HOR_RES      368
#define DISP_VER_RES      448

// Partial rendering frame buffer height and size allocation
#define DISP_BUF_HEIGHT   44
#define DISP_BUF_SIZE     (DISP_HOR_RES * DISP_BUF_HEIGHT)

// PPG waveform visualization parameters
#define PPG_RING_BUF_SIZE 100
#define PPG_AC_SCALING_GAIN 0.05f

// Global drivers handles
static esp_lcd_panel_handle_t g_panel_handle = NULL;
static esp_lcd_touch_handle_t g_touch_handle = NULL;

// Recursive mutex to ensure thread-safe LVGL calls across FreeRTOS tasks
static SemaphoreHandle_t lvgl_mux = NULL;
static bool g_sos_initialized = false;

// LVGL Screen Handles
static lv_obj_t *scr_dashboard = NULL;
static lv_obj_t *scr_ble       = NULL;
static lv_obj_t *scr_ppg       = NULL;
static lv_obj_t *scr_motion    = NULL;
static lv_obj_t *scr_temperature = NULL;
static lv_obj_t *scr_sos       = NULL;
// Back-stack tracking to restore active screen before SOS interrupt
static lv_obj_t *scr_previous_before_sos = NULL;

// Dashboard UI Components
static lv_obj_t *btn_dash_sos_tile  = NULL;
static lv_obj_t *lbl_dash_sos_tile  = NULL;
static lv_obj_t *lbl_dash_ble_badge = NULL;
static lv_obj_t *lbl_dash_steps     = NULL;

// BLE Screen Components
static lv_obj_t *lbl_ble_state_desc = NULL;
static lv_obj_t *btn_ble_toggle     = NULL;
static lv_obj_t *lbl_ble_btn        = NULL;

// PPG Screen Components
static lv_obj_t *lbl_ppg_hr_val   = NULL;
static lv_obj_t *lbl_ppg_spo2_val = NULL;
static lv_obj_t *chart_ppg       = NULL;
static lv_chart_series_t *ser_ppg_ir = NULL;

// Skin Temp Screen Components
static lv_obj_t *btn_temperature_snapshot = NULL;
static lv_obj_t *lbl_temperature = NULL;
static lv_obj_t *lbl_temperature_status = NULL;

// SOS Screen Components
static lv_obj_t *card_sos_main    = NULL;
static lv_obj_t *lbl_sos_status   = NULL;
static lv_obj_t *lbl_sos_subtext  = NULL;
static lv_obj_t *btn_sos_primary  = NULL;
static lv_obj_t *lbl_sos_btn_p    = NULL;
static lv_obj_t *btn_sos_secondary = NULL;
static lv_obj_t *lbl_sos_btn_s    = NULL;

/* 
 * Single-Producer Single-Consumer (SPSC) Lock-Free Ring Buffer
 * Ingests high-frequency PPG sensor samples safely from sensor tasks 
 * into the UI rendering loop without locking mutexes.
 */
static uint32_t g_ppg_ring_buf[PPG_RING_BUF_SIZE];
static _Atomic uint32_t g_ppg_buf_head = 0;
static _Atomic uint32_t g_ppg_buf_tail = 0;

// Low-pass Exponential Moving Average (EMA) baseline tracker for DC component removal
static float g_ppg_dc_baseline = 0.0f;
static bool g_ppg_dc_initialized = false;

// Motion Screen Components
static lv_obj_t *lbl_accel_x_val = NULL;
static lv_obj_t *lbl_accel_y_val = NULL;
static lv_obj_t *lbl_accel_z_val = NULL;
static lv_obj_t *lbl_gyro_x_val  = NULL;
static lv_obj_t *lbl_gyro_y_val  = NULL;
static lv_obj_t *lbl_gyro_z_val  = NULL;

static ble_ui_state_t current_ble_state = BLE_UI_STATE_STOPPED;
static uint32_t last_ui_update_ms = 0;
static sos_state_t last_observed_sos_state = SOS_STATE_IDLE;

static void update_sos_ui(void);

/**
 * Format float values into signed strings with 3 decimal places without soft-float printf bloat.
 */
static void format_float_3dec(char *buf, size_t max_len, const char *prefix, float val, const char *suffix)
{
    char sign = (val < 0) ? '-' : '+';
    float abs_val = (val < 0) ? -val : val;
    int whole = (int)abs_val;
    int thousandths = (int)((abs_val - whole) * 1000.0f + 0.5f);
    if (thousandths >= 1000) {
        whole++;
        thousandths -= 1000;
    }
    snprintf(buf, max_len, "%s %c%d.%03d %s", prefix, sign, whole, thousandths, suffix);
}

/**
 * Format float values into signed strings with 2 decimal places.
 */
static void format_float_2dec(char *buf, size_t max_len, const char *prefix, float val, const char *suffix)
{
    char sign = (val < 0) ? '-' : '+';
    float abs_val = (val < 0) ? -val : val;
    int whole = (int)abs_val;
    int hundredths = (int)((abs_val - whole) * 100.0f + 0.5f);
    if (hundredths >= 100) {
        whole++;
        hundredths -= 100;
    }
    snprintf(buf, max_len, "%s %c%d.%02d %s", prefix, sign, whole, hundredths, suffix);
}

/**
 * LVGL Display Flush Callback: Pushes rendered frame buffers to AMOLED screen via ESP LCD API.
 */
static void lvgl_flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_map)
{
    esp_lcd_panel_draw_bitmap(g_panel_handle, area->x1, area->y1, area->x2 + 1, area->y2 + 1, color_map);
    lv_disp_flush_ready(drv);
}

/**
 * LVGL Touchpad Read Callback: Queries CST816S touch controller and feeds coordinates to LVGL.
 */
static void lvgl_touch_cb(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    esp_lcd_touch_point_data_t touch_points[1];
    uint8_t touch_cnt = 0;

    esp_lcd_touch_read_data(g_touch_handle);
    esp_err_t err = esp_lcd_touch_get_data(
        g_touch_handle, touch_points, &touch_cnt, 1);

    if (err == ESP_OK && touch_cnt > 0) {
        data->point.x = touch_points[0].x;
        data->point.y = touch_points[0].y;
        data->state = LV_INDEV_STATE_PR;
    } else {
        data->state = LV_INDEV_STATE_REL;
    }
}

/**
 * FreeRTOS dedicated task to maintain LVGL internal tick timer (10ms tick interval).
 */
static void lvgl_tick_task(void *arg)
{
    (void) arg;
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(10));
        lv_tick_inc(10);
    }
}

/**
 * Helper utility to apply consistent card container styling across screens.
 */
static void apply_card_style(lv_obj_t *card)
{
    lv_obj_set_style_bg_color(card, lv_color_hex(0x12141A), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 16, LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(card, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 12, LV_PART_MAIN);
}

// Navigation event handlers
static void nav_to_ble_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        lv_scr_load_anim(scr_ble, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
    }
}

static void nav_to_ppg_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        lv_scr_load_anim(scr_ppg, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
    }
}

static void nav_to_motion_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        lv_scr_load_anim(scr_motion, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
    }
}

static void nav_to_temperature_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        lv_scr_load_anim(scr_temperature, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
    }
}

static void temperature_snapshot_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        sensor_hub_request_temperature_snapshot();
    }
}

static void nav_to_sos_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        if (!g_sos_initialized) return;
        // Save current active screen so we can restore it after exiting SOS
        scr_previous_before_sos = lv_scr_act();
        lv_scr_load_anim(scr_sos, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
    }
}

/**
 * Evaluates target return screen and handles SOS cancellation logic before exiting.
 */
static void perform_return_navigation(void)
{
    sos_state_t st = sos_get_state();

    // Prevent navigation away from SOS screen during active fall evaluation/countdown
    if (st == SOS_STATE_FALL_SUSPECTED || st == SOS_STATE_FALL_CONFIRMATION_PENDING) {
        return;
    }

    // Cancel pending manual activation requests if user navigates back
    if (st == SOS_STATE_MANUAL_CONFIRM_PENDING) {
        sos_request_cancel();
    }

    lv_obj_t *target_scr = (scr_previous_before_sos != NULL) ? scr_previous_before_sos : scr_dashboard;
    lv_scr_load_anim(target_scr, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 200, 0, false);
    scr_previous_before_sos = NULL;
}

static void nav_to_dashboard_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        perform_return_navigation();
    }
}

// Right swipe gesture to return back to dashboard
static void gest_back_to_dashboard_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_GESTURE) {
        lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_get_act());
        if (dir == LV_DIR_RIGHT) {
            perform_return_navigation();
        }
    }
}

/**
 * Primary button logic handler on SOS screen context dependent on current SOS state Machine.
 */
static void sos_primary_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        sos_state_t st = sos_get_state();
        esp_err_t err = ESP_OK;

        if (st == SOS_STATE_IDLE) {
            err = sos_request_manual_activation();
        } else if (st == SOS_STATE_MANUAL_CONFIRM_PENDING) {
            err = sos_confirm_manual_activation();
        } else if (st == SOS_STATE_FALL_CONFIRMATION_PENDING) {
            err = sos_confirm_fall_activation();
        } else if (st == SOS_STATE_ACTIVE_LOCAL) {
            err = sos_request_cancel();
            if (err == ESP_OK) {
                update_sos_ui();
                perform_return_navigation();
            }
        }

        if (err != ESP_OK) {
            ESP_LOGE(TAG, "SOS primary action error: %d", err);
        } else {
            update_sos_ui();
        }
    }
}

/**
 * Secondary action/Cancel button callback for SOS overlay screen.
 */
static void sos_secondary_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        esp_err_t err = sos_request_cancel();
        if (err == ESP_OK) {
            update_sos_ui();
            perform_return_navigation();
        } else {
            ESP_LOGE(TAG, "SOS cancel action error: %d", err);
        }
    }
}

/**
 * Screen load callback for PPG screen: Flushes stale SPSC ring buffer data and resets chart baseline.
 */
static void scr_ppg_loaded_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_SCREEN_LOADED) {
        // Start a fresh PPG session.
        uint32_t current_head = atomic_load_explicit(
            &g_ppg_buf_head, memory_order_acquire);

        atomic_store_explicit(
            &g_ppg_buf_tail, current_head, memory_order_release);

        g_ppg_dc_initialized = false;

        if (chart_ppg && ser_ppg_ir) {
            lv_chart_set_all_value(
                chart_ppg, ser_ppg_ir, LV_CHART_POINT_NONE);
            lv_chart_refresh(chart_ppg);
        }

        sensor_hub_set_ppg_enabled(true);

    } else if (code == LV_EVENT_SCREEN_UNLOADED) {
        // Stop acquisition when leaving the PPG screen.
        sensor_hub_set_ppg_enabled(false);
    }
}

static void scr_temperature_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_SCREEN_LOADED) {
        if (lbl_temperature) {
            lv_label_set_text(
                lbl_temperature,
                "--.-- °C");
        }

        sensor_hub_set_temperature_enabled(true);
    } else if (code == LV_EVENT_SCREEN_UNLOADED) {
        sensor_hub_set_temperature_enabled(false);
    }
}

/**
 * Toggle handler for BLE advertising state.
 */
static void ble_toggle_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        if (current_ble_state == BLE_UI_STATE_STOPPED) {
            ble_telemetry_start();
            ui_update_ble_status(BLE_UI_STATE_ADVERTISING);
        } else {
            ble_telemetry_stop();
            ui_update_ble_status(BLE_UI_STATE_STOPPED);
        }
    }
}

/**
 * Reusable layout builder for uniform top navigation bar across sub-screens.
 */
static lv_obj_t* create_header_bar(lv_obj_t *parent, const char *title)
{
    lv_obj_t *header = lv_obj_create(parent);
    lv_obj_set_size(header, 344, 48);
    lv_obj_align(header, LV_ALIGN_TOP_MID, 0, HEADER_TOP_OFFSET);
    apply_card_style(header);
    lv_obj_clear_flag(header, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *btn_back = lv_btn_create(header);
    lv_obj_set_size(btn_back, 80, 32);
    lv_obj_align(btn_back, LV_ALIGN_LEFT_MID, -4, 0);
    lv_obj_set_style_bg_color(btn_back, lv_color_hex(0x1F2430), LV_PART_MAIN);
    lv_obj_set_style_radius(btn_back, 8, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn_back, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(btn_back, nav_to_dashboard_cb, LV_EVENT_CLICKED, NULL);

    // Extra hit area above the visible back button.
    lv_area_t back_coords;
    lv_obj_get_coords(btn_back, &back_coords);

    lv_obj_t *back_hit = lv_obj_create(parent);
    lv_obj_clear_flag(back_hit, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(back_hit, 80, 22);
    lv_obj_set_pos(back_hit, back_coords.x1, 1);
    lv_obj_set_style_bg_opa(back_hit, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(back_hit, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(back_hit, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(back_hit, 0, LV_PART_MAIN);
    lv_obj_add_flag(back_hit, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        back_hit, nav_to_dashboard_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_back = lv_label_create(btn_back);
    lv_label_set_text(lbl_back, "< Home");
    lv_obj_set_style_text_color(lbl_back, lv_color_hex(0x00E5FF), LV_PART_MAIN);
    lv_obj_center(lbl_back);

    lv_obj_t *lbl_title = lv_label_create(header);
    lv_label_set_text(lbl_title, title);
    lv_obj_set_style_text_color(lbl_title, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_align(lbl_title, LV_ALIGN_RIGHT_MID, -6, 0);

    return header;
}

/**
 * Instantiates LVGL objects and widgets for main Dashboard screen.
 */
static void build_dashboard_screen(void)
{
    scr_dashboard = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_dashboard, lv_color_black(), LV_PART_MAIN);
    // lv_obj_add_event_cb(scr_dashboard, gest_dashboard_cb, LV_EVENT_GESTURE, NULL);

    lv_obj_t *top_bar = lv_btn_create(scr_dashboard);
    lv_obj_set_size(top_bar, 344, 44);
    lv_obj_align(top_bar, LV_ALIGN_TOP_MID, 0, HEADER_TOP_OFFSET);
    lv_obj_set_style_bg_color(top_bar, lv_color_hex(0x12141A), LV_PART_MAIN);
    lv_obj_set_style_radius(top_bar, 14, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(top_bar, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(top_bar, nav_to_ble_cb, LV_EVENT_CLICKED, NULL);

    // Extra hit area above the visible dashboard bar.
    lv_obj_t *top_bar_hit = lv_obj_create(scr_dashboard);
    lv_obj_clear_flag(top_bar_hit, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(top_bar_hit, 344, 14);
    lv_obj_align(top_bar_hit, LV_ALIGN_TOP_MID, 0, 1);
    lv_obj_set_style_bg_opa(top_bar_hit, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(top_bar_hit, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(top_bar_hit, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(top_bar_hit, 0, LV_PART_MAIN);
    lv_obj_add_flag(top_bar_hit, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(
        top_bar_hit, nav_to_ble_cb, LV_EVENT_CLICKED, NULL);

    lbl_dash_ble_badge = lv_label_create(top_bar);
    lv_label_set_text(lbl_dash_ble_badge, "BLE: STOPPED");
    lv_obj_set_style_text_color(lbl_dash_ble_badge, lv_color_hex(0x888899), LV_PART_MAIN);
    lv_obj_align(lbl_dash_ble_badge, LV_ALIGN_LEFT_MID, 8, 0);

    lv_obj_t *lbl_ble_nav = lv_label_create(top_bar);
    lv_label_set_text(lbl_ble_nav, "SETTINGS");
    lv_obj_set_style_text_color(lbl_ble_nav, lv_color_hex(0x00E5FF), LV_PART_MAIN);
    lv_obj_align(lbl_ble_nav, LV_ALIGN_RIGHT_MID, -8, 0);

    lv_obj_t *card_steps = lv_obj_create(scr_dashboard);
    lv_obj_set_size(card_steps, 344, 140);
    lv_obj_align(card_steps, LV_ALIGN_TOP_MID, 0, 70);
    apply_card_style(card_steps);

    lv_obj_t *lbl_steps_hdr = lv_label_create(card_steps);
    lv_label_set_text(lbl_steps_hdr, "STEPS");
    lv_obj_set_style_text_color(lbl_steps_hdr, lv_color_hex(0x00E5FF), LV_PART_MAIN);
    lv_obj_align(lbl_steps_hdr, LV_ALIGN_TOP_LEFT, 6, 2);

    lbl_dash_steps = lv_label_create(card_steps);
    lv_obj_set_width(lbl_dash_steps, 280);
    lv_label_set_text(lbl_dash_steps, "0");
    lv_obj_set_style_text_color(lbl_dash_steps, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_text_align(lbl_dash_steps, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(lbl_dash_steps, &lv_font_montserrat_40, LV_PART_MAIN);
    lv_obj_align(lbl_dash_steps, LV_ALIGN_CENTER, 0, -4);

    // Grid layout for tile application launcher
    lv_obj_t *btn_ppg = lv_btn_create(scr_dashboard);
    lv_obj_set_size(btn_ppg, 164, 72);
    lv_obj_align(btn_ppg, LV_ALIGN_TOP_LEFT, 12, 220);
    lv_obj_set_style_bg_color(btn_ppg, lv_color_hex(0x12141A), LV_PART_MAIN);
    lv_obj_set_style_radius(btn_ppg, 14, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn_ppg, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(btn_ppg, nav_to_ppg_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_ppg_title = lv_label_create(btn_ppg);
    lv_label_set_text(lbl_ppg_title, "PPG");
    lv_obj_set_style_text_color(lbl_ppg_title, lv_color_hex(0x64D2FF), LV_PART_MAIN);
    lv_obj_align(lbl_ppg_title, LV_ALIGN_CENTER, 0, 0);

    lv_obj_t *btn_motion = lv_btn_create(scr_dashboard);
    lv_obj_set_size(btn_motion, 164, 72);
    lv_obj_align(btn_motion, LV_ALIGN_TOP_RIGHT, -12, 220);
    lv_obj_set_style_bg_color(btn_motion, lv_color_hex(0x12141A), LV_PART_MAIN);
    lv_obj_set_style_radius(btn_motion, 14, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn_motion, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(btn_motion, nav_to_motion_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *lbl_motion_title = lv_label_create(btn_motion);
    lv_label_set_text(lbl_motion_title, "MOTION");
    lv_obj_set_style_text_color(lbl_motion_title, lv_color_hex(0x30D158), LV_PART_MAIN);
    lv_obj_align(lbl_motion_title, LV_ALIGN_CENTER, 0, 0);

    lv_obj_t *btn_temperature = lv_btn_create(scr_dashboard);
    lv_obj_set_size(btn_temperature, 164, 72);
    lv_obj_align(btn_temperature, LV_ALIGN_TOP_LEFT, 12, 304);
    lv_obj_set_style_bg_color(btn_temperature, lv_color_hex(0x12141A), LV_PART_MAIN);
    lv_obj_set_style_radius(btn_temperature, 14, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn_temperature, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(btn_temperature, nav_to_temperature_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *lbl_temperature_tile = lv_label_create(btn_temperature);
    lv_label_set_text(lbl_temperature_tile, "SKIN TEMP");
    lv_obj_set_style_text_color(lbl_temperature_tile, lv_color_hex(0xFF9500), LV_PART_MAIN);
    lv_obj_center(lbl_temperature_tile);

    btn_dash_sos_tile = lv_btn_create(scr_dashboard);
    lv_obj_set_size(btn_dash_sos_tile, 164, 72);
    lv_obj_align(btn_dash_sos_tile, LV_ALIGN_TOP_RIGHT, -12, 304);
    lv_obj_set_style_bg_color(btn_dash_sos_tile, lv_color_hex(0x330000), LV_PART_MAIN);
    lv_obj_set_style_radius(btn_dash_sos_tile, 14, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn_dash_sos_tile, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(btn_dash_sos_tile, nav_to_sos_cb, LV_EVENT_CLICKED, NULL);

    lbl_dash_sos_tile = lv_label_create(btn_dash_sos_tile);
    lv_label_set_text(lbl_dash_sos_tile, "SOS");
    lv_obj_set_style_text_color(lbl_dash_sos_tile, lv_color_hex(0xFF3B30), LV_PART_MAIN);
    lv_obj_align(lbl_dash_sos_tile, LV_ALIGN_CENTER, 0, 0);
}

static void build_temperature_screen(void)
{
    scr_temperature = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_temperature, lv_color_black(), LV_PART_MAIN);
    lv_obj_add_event_cb(
        scr_temperature, gest_back_to_dashboard_cb, LV_EVENT_GESTURE, NULL);
    lv_obj_add_event_cb(
        scr_temperature, scr_temperature_event_cb, LV_EVENT_ALL, NULL);

    create_header_bar(scr_temperature, "SKIN TEMPERATURE");

    lv_obj_t *card = lv_obj_create(scr_temperature);
    lv_obj_set_size(card, 344, 280);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 90);
    apply_card_style(card);

    lv_obj_t *header = lv_label_create(card);
    lv_label_set_text(header, "SKIN TEMP");
    lv_obj_set_style_text_color(
        header, lv_color_hex(0xFF9500), LV_PART_MAIN);
    lv_obj_align(header, LV_ALIGN_TOP_MID, 0, 20);

    lbl_temperature = lv_label_create(card);
    lv_label_set_text(lbl_temperature, "--.-- °C");
    lv_obj_set_width(lbl_temperature, 320);
    lv_label_set_long_mode(lbl_temperature, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_color(lbl_temperature, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_align(lbl_temperature, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(
        lbl_temperature, &lv_font_montserrat_36, LV_PART_MAIN);
    lv_obj_align(lbl_temperature, LV_ALIGN_CENTER, 0, -10);

    lbl_temperature_status = lv_label_create(card);
    lv_label_set_text(lbl_temperature_status, "");
    lv_obj_set_style_text_color(
        lbl_temperature_status, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(lbl_temperature_status, LV_ALIGN_CENTER, 0, -10);

    btn_temperature_snapshot = lv_btn_create(card);
    lv_obj_set_size(btn_temperature_snapshot, 240, 56);
    lv_obj_align(btn_temperature_snapshot, LV_ALIGN_BOTTOM_MID, 0, -16);
    lv_obj_add_event_cb(
        btn_temperature_snapshot,
        temperature_snapshot_btn_cb,
        LV_EVENT_CLICKED,
        NULL);

    lv_obj_t *snapshot_label = lv_label_create(btn_temperature_snapshot);
    lv_label_set_text(snapshot_label, "TAKE READING");
    lv_obj_center(snapshot_label);
}

/**
 * Builds the Bluetooth management view.
 */
static void build_ble_screen(void)
{
    scr_ble = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_ble, lv_color_black(), LV_PART_MAIN);
    lv_obj_add_event_cb(scr_ble, gest_back_to_dashboard_cb, LV_EVENT_GESTURE, NULL);

    create_header_bar(scr_ble, "BLUETOOTH");

    lv_obj_t *card_ble = lv_obj_create(scr_ble);
    lv_obj_set_size(card_ble, 344, 360);
    lv_obj_align(card_ble, LV_ALIGN_TOP_MID, 0, 68);
    apply_card_style(card_ble);
    lv_obj_clear_flag(card_ble, LV_OBJ_FLAG_SCROLLABLE);

    lbl_ble_state_desc = lv_label_create(card_ble);
    lv_obj_set_width(lbl_ble_state_desc, 300);
    lv_label_set_long_mode(lbl_ble_state_desc, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_ble_state_desc, "STATE: STOPPED");
    lv_obj_set_style_text_color(lbl_ble_state_desc, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_text_align(lbl_ble_state_desc, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(lbl_ble_state_desc, LV_ALIGN_TOP_MID, 0, 40);

    btn_ble_toggle = lv_btn_create(card_ble);
    lv_obj_set_size(btn_ble_toggle, 280, 70);
    lv_obj_align(btn_ble_toggle, LV_ALIGN_CENTER, 0, 30);
    lv_obj_set_style_bg_color(btn_ble_toggle, lv_color_hex(0x0066CC), LV_PART_MAIN);
    lv_obj_set_style_radius(btn_ble_toggle, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn_ble_toggle, 0, LV_PART_MAIN);
    lv_obj_clear_flag(btn_ble_toggle, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(btn_ble_toggle, ble_toggle_btn_cb, LV_EVENT_CLICKED, NULL);

    lbl_ble_btn = lv_label_create(btn_ble_toggle);
    lv_obj_set_width(lbl_ble_btn, 260);
    lv_label_set_text(lbl_ble_btn, "START TELEMETRY");
    lv_obj_set_style_text_color(lbl_ble_btn, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_align(lbl_ble_btn, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_center(lbl_ble_btn);
}

/**
 * Builds the PPG optical heart rate monitor screen and real-time chart canvas.
 */
static void build_ppg_screen(void)
{
    scr_ppg = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_ppg, lv_color_black(), LV_PART_MAIN);
    lv_obj_add_event_cb(scr_ppg, gest_back_to_dashboard_cb, LV_EVENT_GESTURE, NULL);
	lv_obj_add_event_cb(scr_ppg, scr_ppg_loaded_cb, LV_EVENT_ALL, NULL);

    create_header_bar(scr_ppg, "OPTICAL PPG");

    lv_obj_t *card_ppg = lv_obj_create(scr_ppg);
    lv_obj_set_size(card_ppg, 344, 250);
    lv_obj_align(card_ppg, LV_ALIGN_TOP_MID, 0, 68);
    apply_card_style(card_ppg);

    lv_obj_t *lbl_ppg_hdr = lv_label_create(card_ppg);
	lv_label_set_text(lbl_ppg_hdr, "HEALTH METRICS");
	lv_obj_set_style_text_color(
		lbl_ppg_hdr, lv_color_hex(0x64D2FF), LV_PART_MAIN);
	lv_obj_align(lbl_ppg_hdr, LV_ALIGN_TOP_LEFT, 6, 4);

	lbl_ppg_hr_val = lv_label_create(card_ppg);
	lv_obj_set_width(lbl_ppg_hr_val, 280);
	lv_label_set_text(lbl_ppg_hr_val, "Heart Rate: -- BPM");
	lv_obj_set_style_text_color(
		lbl_ppg_hr_val, lv_color_white(), LV_PART_MAIN);
	lv_obj_align(lbl_ppg_hr_val, LV_ALIGN_TOP_LEFT, 6, 50);

	lbl_ppg_spo2_val = lv_label_create(card_ppg);
	lv_obj_set_width(lbl_ppg_spo2_val, 280);
	lv_label_set_text(lbl_ppg_spo2_val, "SpO2: -- %");
	lv_obj_set_style_text_color(
		lbl_ppg_spo2_val, lv_color_hex(0x30D158), LV_PART_MAIN);
	lv_obj_align(lbl_ppg_spo2_val, LV_ALIGN_TOP_LEFT, 6, 110);

    // Chart widget configuration for live PPG pulse wave preview
    chart_ppg = lv_chart_create(scr_ppg);
    lv_obj_set_size(chart_ppg, 344, 100);
    lv_obj_align(chart_ppg, LV_ALIGN_TOP_MID, 0, 328);
    lv_obj_set_style_bg_color(chart_ppg, lv_color_hex(0x12141A), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(chart_ppg, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(chart_ppg, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(chart_ppg, 16, LV_PART_MAIN);

    lv_chart_set_type(chart_ppg, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(chart_ppg, 100);
    lv_chart_set_range(chart_ppg, LV_CHART_AXIS_PRIMARY_Y, 0, 100);
    lv_obj_set_style_size(chart_ppg, 0, LV_PART_INDICATOR);

    ser_ppg_ir = lv_chart_add_series(chart_ppg, lv_color_hex(0x30D158), LV_CHART_AXIS_PRIMARY_Y);
}

/**
 * Builds the Motion IMU screen displaying 6-axis IMU metrics.
 */
static void build_motion_screen(void)
{
    scr_motion = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_motion, lv_color_black(), LV_PART_MAIN);
    lv_obj_add_event_cb(scr_motion, gest_back_to_dashboard_cb, LV_EVENT_GESTURE, NULL);

    create_header_bar(scr_motion, "MOTION IMU");

    lv_obj_t *card_accel = lv_obj_create(scr_motion);
    lv_obj_set_size(card_accel, 344, 170);
    lv_obj_align(card_accel, LV_ALIGN_TOP_MID, 0, 68);
    apply_card_style(card_accel);

    lv_obj_t *lbl_accel_hdr = lv_label_create(card_accel);
    lv_label_set_text(lbl_accel_hdr, "ACCELEROMETER (g)");
    lv_obj_set_style_text_color(lbl_accel_hdr, lv_color_hex(0x30D158), LV_PART_MAIN);
    lv_obj_align(lbl_accel_hdr, LV_ALIGN_TOP_LEFT, 6, 2);

    lbl_accel_x_val = lv_label_create(card_accel);
    lv_obj_set_width(lbl_accel_x_val, 280);
    lv_label_set_text(lbl_accel_x_val, "X: +0.000 g");
    lv_obj_set_style_text_color(lbl_accel_x_val, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_align(lbl_accel_x_val, LV_ALIGN_TOP_LEFT, 6, 36);

    lbl_accel_y_val = lv_label_create(card_accel);
    lv_obj_set_width(lbl_accel_y_val, 280);
    lv_label_set_text(lbl_accel_y_val, "Y: +0.000 g");
    lv_obj_set_style_text_color(lbl_accel_y_val, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_align(lbl_accel_y_val, LV_ALIGN_TOP_LEFT, 6, 72);

    lbl_accel_z_val = lv_label_create(card_accel);
    lv_obj_set_width(lbl_accel_z_val, 280);
    lv_label_set_text(lbl_accel_z_val, "Z: +0.000 g");
    lv_obj_set_style_text_color(lbl_accel_z_val, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_align(lbl_accel_z_val, LV_ALIGN_TOP_LEFT, 6, 108);

    lv_obj_t *card_gyro = lv_obj_create(scr_motion);
    lv_obj_set_size(card_gyro, 344, 180);
    lv_obj_align(card_gyro, LV_ALIGN_TOP_MID, 0, 248);
    apply_card_style(card_gyro);

    lv_obj_t *lbl_gyro_hdr = lv_label_create(card_gyro);
    lv_label_set_text(lbl_gyro_hdr, "GYROSCOPE (dps)");
    lv_obj_set_style_text_color(lbl_gyro_hdr, lv_color_hex(0x00E5FF), LV_PART_MAIN);
    lv_obj_align(lbl_gyro_hdr, LV_ALIGN_TOP_LEFT, 6, 2);

    lbl_gyro_x_val = lv_label_create(card_gyro);
    lv_obj_set_width(lbl_gyro_x_val, 280);
    lv_label_set_text(lbl_gyro_x_val, "X: +0.00 dps");
    lv_obj_set_style_text_color(lbl_gyro_x_val, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_align(lbl_gyro_x_val, LV_ALIGN_TOP_LEFT, 6, 36);

    lbl_gyro_y_val = lv_label_create(card_gyro);
    lv_obj_set_width(lbl_gyro_y_val, 280);
    lv_label_set_text(lbl_gyro_y_val, "Y: +0.00 dps");
    lv_obj_set_style_text_color(lbl_gyro_y_val, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_align(lbl_gyro_y_val, LV_ALIGN_TOP_LEFT, 6, 72);

    lbl_gyro_z_val = lv_label_create(card_gyro);
    lv_obj_set_width(lbl_gyro_z_val, 280);
    lv_label_set_text(lbl_gyro_z_val, "Z: +0.00 dps");
    lv_obj_set_style_text_color(lbl_gyro_z_val, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_align(lbl_gyro_z_val, LV_ALIGN_TOP_LEFT, 6, 108);
}

/**
 * Builds Emergency SOS action screen.
 */
static void build_sos_screen(void)
{
    scr_sos = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_sos, lv_color_black(), LV_PART_MAIN);
    lv_obj_add_event_cb(scr_sos, gest_back_to_dashboard_cb, LV_EVENT_GESTURE, NULL);

    create_header_bar(scr_sos, "EMERGENCY SOS");

    card_sos_main = lv_obj_create(scr_sos);
    lv_obj_set_size(card_sos_main, 344, 360);
    lv_obj_align(card_sos_main, LV_ALIGN_TOP_MID, 0, 68);
    apply_card_style(card_sos_main);
    lv_obj_clear_flag(card_sos_main, LV_OBJ_FLAG_SCROLLABLE);

    lbl_sos_status = lv_label_create(card_sos_main);
    lv_obj_set_width(lbl_sos_status, 300);
    lv_label_set_text(lbl_sos_status, "SYSTEM READY");
    lv_obj_set_style_text_color(lbl_sos_status, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_text_align(lbl_sos_status, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(lbl_sos_status, LV_ALIGN_TOP_MID, 0, 15);

    lbl_sos_subtext = lv_label_create(card_sos_main);
    lv_obj_set_width(lbl_sos_subtext, 300);
    lv_label_set_long_mode(lbl_sos_subtext, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_sos_subtext, "Press TRIGGER SOS to open manual confirmation.");
    lv_obj_set_style_text_color(lbl_sos_subtext, lv_color_hex(0x888899), LV_PART_MAIN);
    lv_obj_set_style_text_align(lbl_sos_subtext, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(lbl_sos_subtext, LV_ALIGN_TOP_MID, 0, 55);

    btn_sos_primary = lv_btn_create(card_sos_main);
    lv_obj_set_size(btn_sos_primary, 280, 64);
    lv_obj_align(btn_sos_primary, LV_ALIGN_TOP_MID, 0, 140);
    lv_obj_set_style_bg_color(btn_sos_primary, lv_color_hex(0x901A1E), LV_PART_MAIN);
    lv_obj_set_style_radius(btn_sos_primary, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn_sos_primary, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(btn_sos_primary, sos_primary_btn_cb, LV_EVENT_CLICKED, NULL);

    lbl_sos_btn_p = lv_label_create(btn_sos_primary);
    lv_label_set_text(lbl_sos_btn_p, "TRIGGER SOS");
    lv_obj_set_style_text_color(lbl_sos_btn_p, lv_color_white(), LV_PART_MAIN);
    lv_obj_center(lbl_sos_btn_p);

    btn_sos_secondary = lv_btn_create(card_sos_main);
    lv_obj_set_size(btn_sos_secondary, 280, 56);
    lv_obj_align(btn_sos_secondary, LV_ALIGN_TOP_MID, 0, 220);
    lv_obj_set_style_bg_color(btn_sos_secondary, lv_color_hex(0x30D158), LV_PART_MAIN);
    lv_obj_set_style_radius(btn_sos_secondary, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn_sos_secondary, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(btn_sos_secondary, sos_secondary_btn_cb, LV_EVENT_CLICKED, NULL);

    lbl_sos_btn_s = lv_label_create(btn_sos_secondary);
    lv_label_set_text(lbl_sos_btn_s, "CANCEL");
    lv_obj_set_style_text_color(lbl_sos_btn_s, lv_color_white(), LV_PART_MAIN);
    lv_obj_center(lbl_sos_btn_s);
}

/**
 * Pushes raw PPG sample batch into lock-free SPSC circular buffer.
 * Thread-safe: called directly from high-priority sensor producer task without holding UI locks.
 */
void ui_ingest_ppg_batch(const ppg_batch_t *batch)
{
    if (!batch || batch->count == 0 || !batch->read_success) return;

    // Load head and tail pointers using C11 atomic primitives
    uint32_t current_head = atomic_load_explicit(&g_ppg_buf_head, memory_order_relaxed);
    uint32_t current_tail = atomic_load_explicit(&g_ppg_buf_tail, memory_order_acquire);

    for (uint8_t i = 0; i < batch->count; i++) {
        uint32_t next_head = (current_head + 1) % PPG_RING_BUF_SIZE;
        // Drop sample if buffer is full
        if (next_head == current_tail) {
            break;
        }
        g_ppg_ring_buf[current_head] = batch->samples[i].ir_cnt;
        current_head = next_head;
    }

    // Publish update to UI consumer thread via atomic store with release semantics
    atomic_store_explicit(&g_ppg_buf_head, current_head, memory_order_release);
}

/**
 * Initializes display driver, touch driver, memory buffers, LVGL engine, screens, and SOS subsystem.
 */
esp_err_t ui_manager_init(i2c_master_bus_handle_t i2c_bus)
{
    lvgl_mux = xSemaphoreCreateRecursiveMutex();

    // Configure AMOLED display hardware panel via ESP LCD Driver API
    esp_lcd_panel_io_handle_t io_handle = NULL;
    bsp_display_config_t disp_config = { .max_transfer_sz = DISP_HOR_RES * DISP_VER_RES * sizeof(uint16_t) };
    bsp_display_new(&disp_config, &g_panel_handle, &io_handle);
    esp_lcd_panel_set_gap(g_panel_handle, 16, 0);
    esp_lcd_panel_disp_on_off(g_panel_handle, true);

    // Configure CST816S capacitive touch controller panel over I2C bus
    esp_lcd_panel_io_handle_t touch_io_handle = NULL;
    esp_lcd_panel_io_i2c_config_t touch_io_config = ESP_LCD_TOUCH_IO_I2C_CST816S_CONFIG();
    touch_io_config.scl_speed_hz = 100000;
    esp_lcd_new_panel_io_i2c(i2c_bus, &touch_io_config, &touch_io_handle);

    esp_lcd_touch_config_t touch_cfg = {
        .x_max = DISP_HOR_RES,
        .y_max = DISP_VER_RES,
        .rst_gpio_num = GPIO_NUM_NC,
        .int_gpio_num = GPIO_NUM_NC,
        .levels = { .reset = 0, .interrupt = 0 },
        .flags = { .swap_xy = 0, .mirror_x = 0, .mirror_y = 0 },
    };
    esp_lcd_touch_new_i2c_cst816s(touch_io_handle, &touch_cfg, &g_touch_handle);

    // Initialize core LVGL graphics engine
    lv_init();
    
    // Allocate dual graphics frame buffers in internal DMA-capable SRAM for fast rendering
    lv_color_t *buf1 = heap_caps_malloc(DISP_BUF_SIZE * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    lv_color_t *buf2 = heap_caps_malloc(DISP_BUF_SIZE * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);

    static lv_disp_draw_buf_t disp_buf;
    lv_disp_draw_buf_init(&disp_buf, buf1, buf2, DISP_BUF_SIZE);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = DISP_HOR_RES;
    disp_drv.ver_res = DISP_VER_RES;
    disp_drv.flush_cb = lvgl_flush_cb;
    disp_drv.draw_buf = &disp_buf;
    lv_disp_drv_register(&disp_drv);

    // Register input pointer driver with LVGL
    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = lvgl_touch_cb;
    lv_indev_drv_register(&indev_drv);

    // Spawn LVGL tick task on FreeRTOS
    xTaskCreate(lvgl_tick_task, "lvgl_tick", 2048, NULL, 5, NULL);

    // Construct UI object hierarchy
    build_dashboard_screen();
    build_ble_screen();
    build_ppg_screen();
    build_motion_screen();
    build_temperature_screen();
    build_sos_screen();

    // Initialize background SOS monitoring task module
    esp_err_t sos_err = sos_manager_init();
    if (sos_err == ESP_OK) {
        g_sos_initialized = true;
    } else {
        ESP_LOGE(TAG, "SOS Manager initialization failed!");
        g_sos_initialized = false;
        if (lbl_dash_sos_tile) {
            lv_label_set_text(lbl_dash_sos_tile, "SOS: OFF");
            lv_obj_set_style_text_color(lbl_dash_sos_tile, lv_color_hex(0x888899), LV_PART_MAIN);
        }
    }

    ui_update_ble_status(current_ble_state);

    // Render initial active screen
    lv_scr_load(scr_dashboard);
    lv_obj_invalidate(scr_dashboard);
    lv_refr_now(NULL);

    ESP_LOGI(TAG, "UI Manager initialized cleanly with SOS integration");
    return ESP_OK;
}

/**
 * Dynamic SOS UI State Machine Handler: Auto-navigates screen stack on critical alert conditions.
 */
static void update_sos_ui(void)
{
    if (!g_sos_initialized) {
        if (scr_sos && lv_scr_act() == scr_sos) {
            lv_label_set_text(lbl_sos_status, "SOS DISABLED");
            lv_obj_set_style_text_color(lbl_sos_status, lv_color_hex(0x888899), LV_PART_MAIN);
            lv_label_set_text(lbl_sos_subtext, "Failed to initialize SOS task.");
            lv_obj_add_flag(btn_sos_primary, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(btn_sos_secondary, LV_OBJ_FLAG_HIDDEN);
        }
        return;
    }

    sos_state_t state = sos_get_state();

    // Force automatic screen navigation to SOS layout upon detecting fall or emergency activation
    if ((state == SOS_STATE_FALL_SUSPECTED ||
         state == SOS_STATE_FALL_CONFIRMATION_PENDING ||
         state == SOS_STATE_ACTIVE_LOCAL) &&
        lv_scr_act() != scr_sos) {
        if (scr_previous_before_sos == NULL) {
            scr_previous_before_sos = lv_scr_act();
        }
        lv_scr_load_anim(scr_sos, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
    }

    // Auto-restore previous operational view once emergency state resolves back to IDLE
    if (state == SOS_STATE_IDLE && last_observed_sos_state != SOS_STATE_IDLE && last_observed_sos_state != SOS_STATE_UNINITIALIZED) {
        if (lv_scr_act() == scr_sos) {
            lv_obj_t *target_scr = (scr_previous_before_sos != NULL) ? scr_previous_before_sos : scr_dashboard;
            lv_scr_load_anim(target_scr, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 200, 0, false);
            scr_previous_before_sos = NULL;
        }
    }

    last_observed_sos_state = state;

    if (!scr_sos || lv_scr_act() != scr_sos) return;

    // Render context-sensitive labels and button visibility matching current SOS status
    switch (state) {
        case SOS_STATE_IDLE:
            lv_label_set_text(lbl_sos_status, "SYSTEM READY");
            lv_obj_set_style_text_color(lbl_sos_status, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
            lv_label_set_text(lbl_sos_subtext, "Press TRIGGER SOS to open manual confirmation.");
            lv_label_set_text(lbl_sos_btn_p, "TRIGGER SOS");
            lv_obj_set_style_bg_color(btn_sos_primary, lv_color_hex(0x901A1E), LV_PART_MAIN);
            lv_obj_clear_flag(btn_sos_primary, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(btn_sos_secondary, LV_OBJ_FLAG_HIDDEN);
            break;

        case SOS_STATE_MANUAL_CONFIRM_PENDING:
            lv_label_set_text(lbl_sos_status, "CONFIRM SOS?");
            lv_obj_set_style_text_color(lbl_sos_status, lv_color_hex(0xFF9500), LV_PART_MAIN);
            lv_label_set_text(lbl_sos_subtext, "Tap CONFIRM SEND to activate local SOS alert.");
            lv_label_set_text(lbl_sos_btn_p, "CONFIRM SEND");
            lv_obj_set_style_bg_color(btn_sos_primary, lv_color_hex(0x901A1E), LV_PART_MAIN);
            lv_label_set_text(lbl_sos_btn_s, "CANCEL");
            lv_obj_set_style_bg_color(btn_sos_secondary, lv_color_hex(0x8E8E93), LV_PART_MAIN);
            lv_obj_clear_flag(btn_sos_primary, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(btn_sos_secondary, LV_OBJ_FLAG_HIDDEN);
            break;

        case SOS_STATE_FALL_SUSPECTED:
            lv_label_set_text(lbl_sos_status, "FALL SUSPECTED!");
            lv_obj_set_style_text_color(lbl_sos_status, lv_color_hex(0xFF9500), LV_PART_MAIN);
            lv_label_set_text(lbl_sos_subtext, "Evaluating recovery motion (3s)...");
            lv_obj_add_flag(btn_sos_primary, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(btn_sos_secondary, LV_OBJ_FLAG_HIDDEN);
            break;

        case SOS_STATE_FALL_CONFIRMATION_PENDING: {
            uint8_t rem = sos_get_countdown_remaining_sec();
            lv_label_set_text_fmt(lbl_sos_status, "FALL DETECTED! (%ds)", rem);
            lv_obj_set_style_text_color(lbl_sos_status, lv_color_hex(0xFF9500), LV_PART_MAIN);
            lv_label_set_text(lbl_sos_subtext, "Are you OK? Tap I'M OK or local SOS will auto-activate.");
            lv_label_set_text(lbl_sos_btn_p, "SEND SOS NOW");
            lv_obj_set_style_bg_color(btn_sos_primary, lv_color_hex(0x901A1E), LV_PART_MAIN);
            lv_label_set_text(lbl_sos_btn_s, "I'M OK");
            lv_obj_set_style_bg_color(btn_sos_secondary, lv_color_hex(0x30D158), LV_PART_MAIN);
            lv_obj_clear_flag(btn_sos_primary, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(btn_sos_secondary, LV_OBJ_FLAG_HIDDEN);
            break;
        }

        case SOS_STATE_ACTIVE_LOCAL:
            lv_label_set_text(lbl_sos_status, "LOCAL ALERT ACTIVE");
            lv_obj_set_style_text_color(lbl_sos_status, lv_color_hex(0x901A1E), LV_PART_MAIN);
            lv_label_set_text(lbl_sos_subtext, "Emergency mode active on watch. Alert NOT sent externally.");
            lv_label_set_text(lbl_sos_btn_p, "RESET ALERT");
            lv_obj_set_style_bg_color(btn_sos_primary, lv_color_hex(0xC65100), LV_PART_MAIN);
            lv_obj_clear_flag(btn_sos_primary, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(btn_sos_secondary, LV_OBJ_FLAG_HIDDEN);
            break;

        case SOS_STATE_UNINITIALIZED:
            break;
    }
}

/**
 * Periodical execution handler called by dedicated GUI task to drive LVGL timers under mutex synchronization.
 */
void ui_manager_task_handler(void)
{
    if (xSemaphoreTakeRecursive(lvgl_mux, pdMS_TO_TICKS(10)) == pdTRUE) {
        update_sos_ui();
        lv_timer_handler();
        xSemaphoreGiveRecursive(lvgl_mux);
    }
}

/**
 * Process inbound telemetry sensor readings and update GUI element text values.
 * Throttled to max 5 Hz (200ms) refresh rate to reduce CPU load.
 */
void ui_update_sensor_readings(const sensor_readings_t *readings)
{
    if (!readings) return;

    // Throttle GUI refresh rate to minimize LVGL layout recalculations
    uint32_t now = xTaskGetTickCount() * portTICK_PERIOD_MS;
    if ((now - last_ui_update_ms) < 200) {
        return;
    }
    last_ui_update_ms = now;

    if (xSemaphoreTakeRecursive(lvgl_mux, pdMS_TO_TICKS(10)) != pdTRUE) {
        return;
    }

    lv_obj_t *act_scr = lv_scr_act();
    char str_buf[32];

    // Reset ring buffer pointers when navigating away from PPG view to discard old data
    if (act_scr != scr_ppg) {
        uint32_t current_head = atomic_load_explicit(&g_ppg_buf_head, memory_order_acquire);
        atomic_store_explicit(&g_ppg_buf_tail, current_head, memory_order_release);
        g_ppg_dc_initialized = false;
    }

    // Selective updates depending on currently active screen view
    if (act_scr == scr_ppg) {
        if (lbl_ppg_hr_val) {
			if (readings->heart_rate_valid) {
				lv_label_set_text_fmt(
					lbl_ppg_hr_val,
					"Heart Rate: %u BPM",
					(unsigned int)readings->heart_rate_bpm);
			} else {
				lv_label_set_text(lbl_ppg_hr_val, "Heart Rate: -- BPM");
			}
		}

		if (lbl_ppg_spo2_val) {
            if (readings->spo2_valid) {
                lv_label_set_text_fmt(
                    lbl_ppg_spo2_val,
                    "SpO2: %u %%",
                    (unsigned int)readings->spo2_percent);
            } else {
                lv_label_set_text(lbl_ppg_spo2_val, "SpO2: -- %");
            }
        }

        // Drain lock-free ring buffer and update LVGL PPG chart line wave
        if (chart_ppg && ser_ppg_ir) {
            uint32_t current_head = atomic_load_explicit(&g_ppg_buf_head, memory_order_acquire);
            uint32_t current_tail = atomic_load_explicit(&g_ppg_buf_tail, memory_order_relaxed);

            while (current_tail != current_head) {
                uint32_t raw_ir = g_ppg_ring_buf[current_tail];
                current_tail = (current_tail + 1) % PPG_RING_BUF_SIZE;

                // High-pass filtering via Exponential Moving Average (EMA) to isolate dynamic AC pulse waveform
                if (!g_ppg_dc_initialized) {
                    g_ppg_dc_baseline = (float)raw_ir;
                    g_ppg_dc_initialized = true;
                } else {
                    g_ppg_dc_baseline += 0.01f * ((float)raw_ir - g_ppg_dc_baseline);
                }

                float ac = (float)raw_ir - g_ppg_dc_baseline;
                // Scale and offset AC signal to fit within chart display Y-range [0, 100]
                int32_t val = 50 + (int32_t)(ac * PPG_AC_SCALING_GAIN);

                if (val < 0) val = 0;
                if (val > 100) val = 100;

                lv_chart_set_next_value(chart_ppg, ser_ppg_ir, (lv_coord_t)val);
            }

            atomic_store_explicit(&g_ppg_buf_tail, current_tail, memory_order_release);
        }
    } else if (act_scr == scr_motion) {
        if (lbl_accel_x_val) {
            format_float_3dec(str_buf, sizeof(str_buf), "X:", readings->accel_x, "g");
            lv_label_set_text(lbl_accel_x_val, str_buf);

            format_float_3dec(str_buf, sizeof(str_buf), "Y:", readings->accel_y, "g");
            lv_label_set_text(lbl_accel_y_val, str_buf);

            format_float_3dec(str_buf, sizeof(str_buf), "Z:", readings->accel_z, "g");
            lv_label_set_text(lbl_accel_z_val, str_buf);
        }

        if (lbl_gyro_x_val) {
            format_float_2dec(str_buf, sizeof(str_buf), "X:", readings->gyro_x, "dps");
            lv_label_set_text(lbl_gyro_x_val, str_buf);

            format_float_2dec(str_buf, sizeof(str_buf), "Y:", readings->gyro_y, "dps");
            lv_label_set_text(lbl_gyro_y_val, str_buf);

            format_float_2dec(str_buf, sizeof(str_buf), "Z:", readings->gyro_z, "dps");
            lv_label_set_text(lbl_gyro_z_val, str_buf);
        }
    }

    xSemaphoreGiveRecursive(lvgl_mux);
}

void ui_update_temperature(float temp_c)
{
    if (xSemaphoreTakeRecursive(lvgl_mux, pdMS_TO_TICKS(10)) != pdTRUE) return;

    if (lbl_temperature && lbl_temperature_status &&
        lv_scr_act() == scr_temperature) {
        if (isnan(temp_c)) {
            lv_label_set_text(lbl_temperature_status, "Reading failed");
            lv_obj_add_flag(lbl_temperature, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(lbl_temperature_status, LV_OBJ_FLAG_HIDDEN);
        } else {
            char text[32];
            snprintf(text, sizeof(text), "%.2f °C", (double)temp_c);
            lv_label_set_text(lbl_temperature, text);
            lv_obj_clear_flag(lbl_temperature, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(lbl_temperature_status, LV_OBJ_FLAG_HIDDEN);
        }
    }

    xSemaphoreGiveRecursive(lvgl_mux);
}

/**
 * Thread-safe API to update pedometer step count on dashboard screen.
 */
void ui_update_step_count(uint32_t step_count)
{
    if (xSemaphoreTakeRecursive(lvgl_mux, pdMS_TO_TICKS(10)) == pdTRUE) {
        if (lbl_dash_steps && lv_scr_act() == scr_dashboard) {
            lv_label_set_text_fmt(lbl_dash_steps, "%lu", (unsigned long)step_count);
        }
        xSemaphoreGiveRecursive(lvgl_mux);
    }
}

/**
 * Thread-safe API to reflect current BLE connection state on dashboard status badge and controls.
 */
void ui_update_ble_status(ble_ui_state_t state)
{
    current_ble_state = state;

    if (xSemaphoreTakeRecursive(lvgl_mux, pdMS_TO_TICKS(10)) == pdTRUE) {
        if (lbl_dash_ble_badge) {
            switch (state) {
                case BLE_UI_STATE_STOPPED:
                    lv_label_set_text(lbl_dash_ble_badge, "BLE: STOPPED");
                    lv_obj_set_style_text_color(lbl_dash_ble_badge, lv_color_hex(0x888899), LV_PART_MAIN);
                    break;
                case BLE_UI_STATE_ADVERTISING:
                    lv_label_set_text(lbl_dash_ble_badge, "BLE: ADV...");
                    lv_obj_set_style_text_color(lbl_dash_ble_badge, lv_color_hex(0xFF9500), LV_PART_MAIN);
                    break;
                case BLE_UI_STATE_CONNECTED:
                    lv_label_set_text(lbl_dash_ble_badge, "BLE: ACTIVE");
                    lv_obj_set_style_text_color(lbl_dash_ble_badge, lv_color_hex(0x30D158), LV_PART_MAIN);
                    break;
            }
        }

        if (lbl_ble_state_desc && lbl_ble_btn) {
            switch (state) {
                case BLE_UI_STATE_STOPPED:
                    lv_label_set_text(lbl_ble_state_desc, "STATE: STOPPED");
                    lv_obj_set_style_text_color(lbl_ble_state_desc, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
                    lv_label_set_text(lbl_ble_btn, "START TELEMETRY");
                    lv_obj_set_style_bg_color(btn_ble_toggle, lv_color_hex(0x0066CC), LV_PART_MAIN);
                    break;
                case BLE_UI_STATE_ADVERTISING:
                    lv_label_set_text(lbl_ble_state_desc, "STATE: ADVERTISING...");
                    lv_obj_set_style_text_color(lbl_ble_state_desc, lv_color_hex(0xFF9500), LV_PART_MAIN);
                    lv_label_set_text(lbl_ble_btn, "STOP TELEMETRY");
                    lv_obj_set_style_bg_color(btn_ble_toggle, lv_color_hex(0xFF3B30), LV_PART_MAIN);
                    break;
                case BLE_UI_STATE_CONNECTED:
                    lv_label_set_text(lbl_ble_state_desc, "STATE: CONNECTED");
                    lv_obj_set_style_text_color(lbl_ble_state_desc, lv_color_hex(0x30D158), LV_PART_MAIN);
                    lv_label_set_text(lbl_ble_btn, "DISCONNECT");
                    lv_obj_set_style_bg_color(btn_ble_toggle, lv_color_hex(0x8E8E93), LV_PART_MAIN);
                    break;
            }
        }
        xSemaphoreGiveRecursive(lvgl_mux);
    }
}
