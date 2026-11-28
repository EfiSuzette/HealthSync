#include "ui_manager.h"
#include "board_power.h"

#include <math.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

#include "ble_telemetry.h"
#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "nvs.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_touch.h"
#include "esp_lcd_touch_cst816s.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "sensor_hub.h"
#include "sos_manager.h"
#include "ui/ui_components.h"
#include "ui/ui_apps.h"
#include "ui/ui_home.h"
#include "ui/ui_motion.h"
#include "ui/ui_ppg.h"
#include "ui/ui_settings.h"
#include "ui/ui_sos.h"
#include "ui/ui_temperature.h"
#include "ui/ui_voice.h"
#include "bsp/esp32_s3_touch_amoled_1_8.h"

static const char *TAG = "UI_MANAGER";

#define DISP_HOR_RES     368
#define DISP_VER_RES     448
#define DISP_BUF_HEIGHT  44
#define DISP_BUF_SIZE    (DISP_HOR_RES * DISP_BUF_HEIGHT)

static esp_lcd_panel_handle_t g_panel_handle = NULL;
static esp_lcd_panel_io_handle_t g_panel_io = NULL;
static esp_lcd_touch_handle_t g_touch_handle = NULL;
static SemaphoreHandle_t lvgl_mux = NULL;

static lv_obj_t *scr_home = NULL;
static lv_obj_t *scr_apps = NULL;
static lv_obj_t *scr_settings = NULL;
static lv_obj_t *scr_settings_bluetooth = NULL;
static lv_obj_t *scr_settings_display = NULL;
static lv_obj_t *scr_settings_datetime = NULL;
static lv_obj_t *scr_settings_info = NULL;
static lv_obj_t *scr_settings_return = NULL;
static lv_obj_t *scr_ppg = NULL;
static lv_obj_t *scr_motion = NULL;
static lv_obj_t *scr_temperature = NULL;
static lv_obj_t *scr_sos = NULL;
static lv_obj_t *scr_previous_before_sos = NULL;
static lv_obj_t *scr_voice = NULL;

static bool g_sos_initialized = false;
static _Atomic ble_ui_state_t current_ble_state = BLE_UI_STATE_STOPPED;
static sos_state_t last_observed_sos_state = SOS_STATE_IDLE;
static uint32_t last_ui_update_ms = 0;

static TickType_t last_touch_tick;
static bool display_is_off;
static bool wake_touch_guard;
static uint8_t display_brightness_percent = 80;
static uint32_t display_timeout_seconds = 15;
static _Atomic bool time_format_24_hour = true;

static void update_sos_ui(void);
static void perform_return_navigation(void);

static void load_display_settings(void)
{
    nvs_handle_t nvs_handle;
    if (nvs_open("watchcfg", NVS_READONLY, &nvs_handle) == ESP_OK) {
        uint8_t saved_percent;
        if (nvs_get_u8(nvs_handle, "brightness", &saved_percent) == ESP_OK &&
            saved_percent >= 5 && saved_percent <= 100) {
            display_brightness_percent = saved_percent;
        }

        uint32_t saved_timeout_seconds;
        if (nvs_get_u32(nvs_handle, "timeout_sec", &saved_timeout_seconds) ==
                ESP_OK &&
            (saved_timeout_seconds == 0 || saved_timeout_seconds == 15 ||
             saved_timeout_seconds == 30 || saved_timeout_seconds == 60)) {
            display_timeout_seconds = saved_timeout_seconds;
        }

        uint8_t saved_time_format;
        if (nvs_get_u8(nvs_handle, "time_24h", &saved_time_format) == ESP_OK &&
            saved_time_format <= 1) {
            atomic_store(&time_format_24_hour, saved_time_format != 0);
        }
        nvs_close(nvs_handle);
    }
}

static void set_display_brightness(uint8_t percent, bool persist)
{
    if (percent < 5) {
        percent = 5;
    } else if (percent > 100) {
        percent = 100;
    }
    display_brightness_percent = percent;

    esp_err_t err = board_display_set_brightness(percent);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Brightness update failed: %s", esp_err_to_name(err));
    }
    ui_settings_set_brightness(percent);

    if (persist) {
        // Discrete presses are saved after each committed brightness change.
        nvs_handle_t nvs_handle;
        err = nvs_open("watchcfg", NVS_READWRITE, &nvs_handle);
        if (err == ESP_OK) {
            err = nvs_set_u8(nvs_handle, "brightness", percent);
            if (err == ESP_OK) {
                err = nvs_commit(nvs_handle);
            }
            nvs_close(nvs_handle);
        }
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Brightness save failed: %s", esp_err_to_name(err));
        }
    }
}

static void set_display_timeout(uint32_t timeout_seconds)
{
    if (timeout_seconds != 0 && timeout_seconds != 15 &&
        timeout_seconds != 30 && timeout_seconds != 60) {
        return;
    }

    display_timeout_seconds = timeout_seconds;
    ui_settings_set_display_timeout(timeout_seconds);

    nvs_handle_t nvs_handle;
    esp_err_t err = nvs_open("watchcfg", NVS_READWRITE, &nvs_handle);
    if (err == ESP_OK) {
        err = nvs_set_u32(nvs_handle, "timeout_sec", timeout_seconds);
        if (err == ESP_OK) {
            err = nvs_commit(nvs_handle);
        }
        nvs_close(nvs_handle);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Display timeout save failed: %s", esp_err_to_name(err));
    }
}

static void set_time_format(bool use_24_hour)
{
    atomic_store(&time_format_24_hour, use_24_hour);
    ui_settings_set_time_format(use_24_hour);

    nvs_handle_t nvs_handle;
    esp_err_t err = nvs_open("watchcfg", NVS_READWRITE, &nvs_handle);
    if (err == ESP_OK) {
        err = nvs_set_u8(nvs_handle, "time_24h", use_24_hour ? 1 : 0);
        if (err == ESP_OK) {
            err = nvs_commit(nvs_handle);
        }
        nvs_close(nvs_handle);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Time format save failed: %s", esp_err_to_name(err));
    }
}

static void lvgl_flush_cb(
    lv_disp_drv_t *drv,
    const lv_area_t *area,
    lv_color_t *color_map)
{
    esp_lcd_panel_draw_bitmap(
        g_panel_handle,
        area->x1,
        area->y1,
        area->x2 + 1,
        area->y2 + 1,
        color_map);
    lv_disp_flush_ready(drv);
}

static void lvgl_touch_cb(
    lv_indev_drv_t *drv,
    lv_indev_data_t *data)
{
    (void)drv;

    esp_lcd_touch_point_data_t touch_points[1];
    uint8_t touch_count = 0;

    esp_lcd_touch_read_data(g_touch_handle);
    esp_err_t err = esp_lcd_touch_get_data(
        g_touch_handle, touch_points, &touch_count, 1);

    if (err == ESP_OK && touch_count > 0) {
        last_touch_tick = xTaskGetTickCount();

        if (display_is_off && !wake_touch_guard) {
            /* Consume the wake contact so it cannot activate a UI control. */
            wake_touch_guard = true;

            esp_err_t wake_err = board_display_wake(
                display_brightness_percent);
            if (wake_err == ESP_OK) {
                display_is_off = false;
            } else {
                ESP_LOGW(TAG, "Display wake failed: %s",
                         esp_err_to_name(wake_err));
            }
        }

        if (wake_touch_guard) {
            data->state = LV_INDEV_STATE_REL;
            return;
        }

        data->point.x = touch_points[0].x;
        data->point.y = touch_points[0].y;
        data->state = LV_INDEV_STATE_PR;
    } else {
        /* Permit normal interaction only after the waking finger is lifted. */
        wake_touch_guard = false;
        data->state = LV_INDEV_STATE_REL;
    }
}

static void lvgl_tick_task(void *arg)
{
    (void)arg;

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(10));
        lv_tick_inc(10);
    }
}

static void nav_to_settings_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        scr_settings_return = lv_scr_act();
        lv_scr_load_anim(
            scr_settings, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
    }
}

static void nav_to_settings_detail(
    lv_event_t *event,
    lv_obj_t *target)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED && target != NULL) {
        lv_scr_load_anim(
            target, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
    }
}

static void nav_to_bluetooth_settings_cb(lv_event_t *event)
{
    nav_to_settings_detail(event, scr_settings_bluetooth);
}

static void nav_to_display_settings_cb(lv_event_t *event)
{
    nav_to_settings_detail(event, scr_settings_display);
}

static void nav_to_datetime_settings_cb(lv_event_t *event)
{
    nav_to_settings_detail(event, scr_settings_datetime);
}

static void nav_to_device_info_settings_cb(lv_event_t *event)
{
    nav_to_settings_detail(event, scr_settings_info);
}

static void nav_to_apps_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_GESTURE) {
        return;
    }

    if (lv_indev_get_gesture_dir(lv_indev_get_act()) == LV_DIR_TOP) {
        lv_scr_load_anim(
            scr_apps, LV_SCR_LOAD_ANIM_MOVE_TOP, 200, 0, false);
    }
}

static void nav_apps_gesture_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_GESTURE) {
        return;
    }

    if (lv_indev_get_gesture_dir(lv_indev_get_act()) == LV_DIR_BOTTOM) {
        lv_scr_load_anim(
            scr_home, LV_SCR_LOAD_ANIM_MOVE_BOTTOM, 200, 0, false);
    }
}

static void nav_to_ppg_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        lv_scr_load_anim(
            scr_ppg, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
    }
}

static void nav_to_motion_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        lv_scr_load_anim(
            scr_motion, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
    }
}

static void nav_to_temperature_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        lv_scr_load_anim(
            scr_temperature, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
    }
}

static void nav_to_sos_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED ||
        !g_sos_initialized) {
        return;
    }

    scr_previous_before_sos = lv_scr_act();
    lv_scr_load_anim(
        scr_sos, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
}

static void nav_to_voice_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_CLICKED) {
        lv_scr_load_anim(
            scr_voice, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
    }
}

static void perform_return_navigation(void)
{
    sos_state_t state = sos_get_state();

    if (state == SOS_STATE_FALL_SUSPECTED ||
        state == SOS_STATE_FALL_CONFIRMATION_PENDING) {
        return;
    }

    if (state == SOS_STATE_MANUAL_CONFIRM_PENDING) {
        sos_request_cancel();
    }

    lv_obj_t *target =
        (scr_previous_before_sos != NULL)
            ? scr_previous_before_sos
            : scr_home;

    lv_scr_load_anim(
        target, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 200, 0, false);
    scr_previous_before_sos = NULL;
}

static void gesture_back_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_GESTURE) {
        return;
    }

    lv_dir_t direction =
        lv_indev_get_gesture_dir(lv_indev_get_act());

    if (direction == LV_DIR_RIGHT) {
        if (lv_scr_act() == scr_sos) {
            perform_return_navigation();
        } else if (lv_scr_act() == scr_settings_bluetooth ||
                   lv_scr_act() == scr_settings_display ||
                   lv_scr_act() == scr_settings_datetime ||
                   lv_scr_act() == scr_settings_info) {
            lv_scr_load_anim(
                scr_settings, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 200, 0, false);
        } else if (lv_scr_act() == scr_settings &&
                   scr_settings_return != NULL) {
            lv_obj_t *target = scr_settings_return;
            scr_settings_return = NULL;
            lv_scr_load_anim(
                target, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 200, 0, false);
        } else {
            lv_scr_load_anim(
                scr_apps, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 200, 0, false);
        }
    }
}

static void ble_toggle_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }

    if (atomic_load_explicit(
            &current_ble_state, memory_order_relaxed) ==
        BLE_UI_STATE_STOPPED) {
        ble_telemetry_start();
    } else {
        ble_telemetry_stop();
    }
}

static void ble_telemetry_state_changed_cb(ble_telemetry_state_t state)
{
    switch (state) {
        case BLE_TELEMETRY_STATE_STOPPED:
            ui_update_ble_status(BLE_UI_STATE_STOPPED);
            break;
        case BLE_TELEMETRY_STATE_ADVERTISING:
            ui_update_ble_status(BLE_UI_STATE_ADVERTISING);
            break;
        case BLE_TELEMETRY_STATE_CONNECTED:
            ui_update_ble_status(BLE_UI_STATE_CONNECTED);
            break;
    }
}

static void sos_refresh_callback(void)
{
    update_sos_ui();
}

static void sos_return_callback(void)
{
    perform_return_navigation();
}

esp_err_t ui_manager_init(i2c_master_bus_handle_t i2c_bus)
{
    lvgl_mux = xSemaphoreCreateRecursiveMutex();
    if (lvgl_mux == NULL) {
        return ESP_ERR_NO_MEM;
    }

    bsp_display_config_t display_config = {
        .max_transfer_sz =
            DISP_HOR_RES * DISP_VER_RES * sizeof(uint16_t)
    };

    bsp_display_new(
        &display_config, &g_panel_handle, &g_panel_io);
    esp_lcd_panel_set_gap(g_panel_handle, 16, 0);
    esp_lcd_panel_disp_on_off(g_panel_handle, true);
    load_display_settings();
    set_display_brightness(display_brightness_percent, false);

    esp_lcd_panel_io_handle_t touch_io = NULL;
    esp_lcd_panel_io_i2c_config_t touch_io_config =
        ESP_LCD_TOUCH_IO_I2C_CST816S_CONFIG();
    touch_io_config.scl_speed_hz = 100000;

    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(
        i2c_bus, &touch_io_config, &touch_io));

    esp_lcd_touch_config_t touch_config = {
        .x_max = DISP_HOR_RES,
        .y_max = DISP_VER_RES,
        .rst_gpio_num = GPIO_NUM_NC,
        .int_gpio_num = GPIO_NUM_NC,
        .levels = {
            .reset = 0,
            .interrupt = 0
        },
        .flags = {
            .swap_xy = 0,
            .mirror_x = 0,
            .mirror_y = 0
        }
    };

    ESP_ERROR_CHECK(esp_lcd_touch_new_i2c_cst816s(
        touch_io, &touch_config, &g_touch_handle));

    last_touch_tick = xTaskGetTickCount();
    
    lv_init();

    lv_color_t *buffer1 = heap_caps_malloc(
        DISP_BUF_SIZE * sizeof(lv_color_t),
        MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    lv_color_t *buffer2 = heap_caps_malloc(
        DISP_BUF_SIZE * sizeof(lv_color_t),
        MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);

    if (buffer1 == NULL || buffer2 == NULL) {
        return ESP_ERR_NO_MEM;
    }

    static lv_disp_draw_buf_t draw_buffer;
    lv_disp_draw_buf_init(
        &draw_buffer, buffer1, buffer2, DISP_BUF_SIZE);

    static lv_disp_drv_t display_driver;
    lv_disp_drv_init(&display_driver);
    display_driver.hor_res = DISP_HOR_RES;
    display_driver.ver_res = DISP_VER_RES;
    display_driver.flush_cb = lvgl_flush_cb;
    display_driver.draw_buf = &draw_buffer;
    lv_disp_drv_register(&display_driver);

    static lv_indev_drv_t input_driver;
    lv_indev_drv_init(&input_driver);
    input_driver.type = LV_INDEV_TYPE_POINTER;
    input_driver.read_cb = lvgl_touch_cb;
    lv_indev_drv_register(&input_driver);

    if (xTaskCreate(
            lvgl_tick_task, "lvgl_tick", 2048, NULL, 5, NULL) != pdPASS) {
        return ESP_FAIL;
    }

    ui_home_navigation_t home_navigation = {
        .open_settings = nav_to_settings_cb,
        .open_ppg = nav_to_ppg_cb,
        .open_motion = nav_to_motion_cb,
        .open_temperature = nav_to_temperature_cb,
        .open_sos = nav_to_sos_cb,
        .open_voice = nav_to_voice_cb,
        .open_apps = nav_to_apps_cb
    };

    scr_home = ui_home_create(&home_navigation);
    scr_settings = ui_settings_create(
        gesture_back_cb,
        nav_to_bluetooth_settings_cb,
        nav_to_display_settings_cb,
        nav_to_datetime_settings_cb,
        nav_to_device_info_settings_cb);
    scr_settings_bluetooth = ui_settings_create_bluetooth(
        gesture_back_cb, ble_toggle_cb);
    scr_settings_display = ui_settings_create_display(
        gesture_back_cb,
        set_display_brightness,
        display_brightness_percent,
        set_display_timeout,
        display_timeout_seconds);
    scr_settings_datetime = ui_settings_create_datetime(
        gesture_back_cb,
        atomic_load(&time_format_24_hour),
        set_time_format);
    const esp_app_desc_t *app_description = esp_app_get_description();
    scr_settings_info = ui_settings_create_device_info(
        gesture_back_cb,
        app_description != NULL ? app_description->version : "unknown");
    scr_ppg = ui_ppg_create(gesture_back_cb);
    scr_motion = ui_motion_create(gesture_back_cb);
    scr_temperature =
        ui_temperature_create(gesture_back_cb);
    scr_sos = ui_sos_create(
        gesture_back_cb,
        sos_refresh_callback,
        sos_return_callback);
    scr_voice = ui_voice_create(gesture_back_cb);

    ui_apps_navigation_t apps_navigation = {
        .open_ppg = nav_to_ppg_cb,
        .open_temperature = nav_to_temperature_cb,
        .open_motion = nav_to_motion_cb,
        .open_sos = nav_to_sos_cb,
        .open_voice = nav_to_voice_cb,
        .open_settings = nav_to_settings_cb
    };
    scr_apps = ui_apps_create(
        &apps_navigation, nav_apps_gesture_cb);

    if (scr_home == NULL || scr_settings == NULL ||
        scr_settings_bluetooth == NULL || scr_settings_display == NULL ||
        scr_settings_datetime == NULL || scr_settings_info == NULL ||
        scr_ppg == NULL ||
        scr_motion == NULL || scr_temperature == NULL || scr_sos == NULL || 
        scr_voice == NULL || scr_apps == NULL) {
        return ESP_ERR_NO_MEM;
    }

    esp_err_t sos_err = sos_manager_init();
    g_sos_initialized = (sos_err == ESP_OK);
    ui_home_set_sos_available(g_sos_initialized);

    if (!g_sos_initialized) {
        ESP_LOGE(TAG, "SOS manager initialization failed: %s",
                 esp_err_to_name(sos_err));
    }

    ui_update_ble_status(atomic_load_explicit(
        &current_ble_state, memory_order_relaxed));
    ble_telemetry_set_state_callback(ble_telemetry_state_changed_cb);

    lv_scr_load(scr_home);
    lv_obj_invalidate(scr_home);
    lv_refr_now(NULL);

    ESP_LOGI(TAG, "UI manager initialized");
    return ESP_OK;
}

static void update_sos_ui(void)
{
    if (!g_sos_initialized) {
        if (scr_sos != NULL && lv_scr_act() == scr_sos) {
            ui_sos_render(false, SOS_STATE_UNINITIALIZED);
        }
        return;
    }

    sos_state_t state = sos_get_state();

    if ((state == SOS_STATE_FALL_SUSPECTED ||
         state == SOS_STATE_FALL_CONFIRMATION_PENDING ||
         state == SOS_STATE_ACTIVE_LOCAL) &&
        lv_scr_act() != scr_sos) {
        if (scr_previous_before_sos == NULL) {
            scr_previous_before_sos = lv_scr_act();
        }

        lv_scr_load_anim(
            scr_sos, LV_SCR_LOAD_ANIM_MOVE_LEFT, 200, 0, false);
    }

    if (state == SOS_STATE_IDLE &&
        last_observed_sos_state != SOS_STATE_IDLE &&
        last_observed_sos_state != SOS_STATE_UNINITIALIZED &&
        lv_scr_act() == scr_sos) {
        lv_obj_t *target =
            (scr_previous_before_sos != NULL)
                ? scr_previous_before_sos
                : scr_home;

        lv_scr_load_anim(
            target, LV_SCR_LOAD_ANIM_MOVE_RIGHT, 200, 0, false);
        scr_previous_before_sos = NULL;
    }

    last_observed_sos_state = state;

    if (lv_scr_act() == scr_sos) {
        ui_sos_render(true, state);
    }
}

static bool display_timeout_is_exempt(lv_obj_t *screen)
{
    return screen == scr_ppg || screen == scr_temperature ||
        screen == scr_motion || screen == scr_sos || screen == scr_voice;
}

void ui_manager_task_handler(void)
{
    if (xSemaphoreTakeRecursive(
            lvgl_mux, pdMS_TO_TICKS(10)) != pdTRUE) {
        return;
    }

    lv_obj_t *current_screen = lv_scr_act();
    sensor_hub_set_sampling_active(
        current_screen == scr_home || current_screen == scr_apps ||
        current_screen == scr_settings);
    sensor_hub_set_dashboard_active(current_screen == scr_home);

    update_sos_ui();

    TickType_t now_ticks = xTaskGetTickCount();
    lv_obj_t *active_screen = lv_scr_act();
    if (display_timeout_is_exempt(active_screen)) {
        /* Keep active workflows visible until the user leaves the screen. */
        last_touch_tick = now_ticks;
        if (display_is_off) {
            esp_err_t wake_err = board_display_wake(
                display_brightness_percent);
            if (wake_err == ESP_OK) {
                display_is_off = false;
            } else {
                ESP_LOGW(TAG, "Display wake failed on exempt screen: %s",
                         esp_err_to_name(wake_err));
            }
        }
    } else if (display_timeout_seconds != 0 && !display_is_off &&
        (now_ticks - last_touch_tick) >=
            pdMS_TO_TICKS(display_timeout_seconds * 1000U)) {
        esp_err_t sleep_err = board_display_sleep();
        if (sleep_err == ESP_OK) {
            display_is_off = true;
        } else {
            ESP_LOGW(TAG, "Display sleep failed: %s",
                     esp_err_to_name(sleep_err));
        }
    }

    lv_timer_handler();
    xSemaphoreGiveRecursive(lvgl_mux);
}

void ui_ingest_ppg_batch(const ppg_batch_t *batch)
{
    ui_ppg_ingest_batch(batch);
}

void ui_update_sensor_readings(const sensor_readings_t *readings)
{
    if (readings == NULL) {
        return;
    }

    uint32_t now = xTaskGetTickCount() * portTICK_PERIOD_MS;
    if ((now - last_ui_update_ms) < 200) {
        return;
    }
    last_ui_update_ms = now;

    if (xSemaphoreTakeRecursive(
            lvgl_mux, pdMS_TO_TICKS(10)) != pdTRUE) {
        return;
    }

    lv_obj_t *active_screen = lv_scr_act();

    if (active_screen == scr_ppg) {
        ui_ppg_update_readings(readings);
    } else {
        ui_ppg_discard_samples();
    }

    if (active_screen == scr_motion) {
        ui_motion_update(readings);
    }

    xSemaphoreGiveRecursive(lvgl_mux);
}

void ui_update_dashboard_vitals(const sensor_readings_t *readings)
{
    if (readings == NULL ||
        xSemaphoreTakeRecursive(
            lvgl_mux, pdMS_TO_TICKS(10)) != pdTRUE) {
        return;
    }

    if (lv_scr_act() == scr_home) {
        ui_home_set_vitals(
            readings->temp_c,
            !isnan(readings->temp_c),
            readings->heart_rate_bpm,
            readings->heart_rate_valid,
            readings->spo2_percent,
            readings->spo2_valid);
    }

    xSemaphoreGiveRecursive(lvgl_mux);
}

void ui_update_temperature(float temp_c)
{
    if (xSemaphoreTakeRecursive(
            lvgl_mux, pdMS_TO_TICKS(10)) != pdTRUE) {
        return;
    }

    if (lv_scr_act() == scr_temperature) {
        ui_temperature_update(temp_c);
    }

    xSemaphoreGiveRecursive(lvgl_mux);
}

void ui_update_step_count(uint32_t step_count)
{
    if (xSemaphoreTakeRecursive(
            lvgl_mux, pdMS_TO_TICKS(10)) != pdTRUE) {
        return;
    }

    if (lv_scr_act() == scr_home) {
        ui_home_set_steps(step_count);
    }

    xSemaphoreGiveRecursive(lvgl_mux);
}

void ui_update_ble_status(ble_ui_state_t state)
{
    atomic_store_explicit(
        &current_ble_state, state, memory_order_relaxed);

    if (lvgl_mux == NULL ||
        xSemaphoreTakeRecursive(lvgl_mux, portMAX_DELAY) != pdTRUE) {
        return;
    }

    ui_home_set_ble_state(state);
    ui_settings_set_ble_state(state);

    xSemaphoreGiveRecursive(lvgl_mux);
}

void ui_update_battery_state(
    bool battery_present,
    bool usb_present,
    bool charging,
    uint8_t battery_percent)
{
    if (lvgl_mux == NULL ||
        xSemaphoreTakeRecursive(lvgl_mux, portMAX_DELAY) != pdTRUE) {
        return;
    }

    ui_home_set_battery_state(
        battery_present, usb_present, charging, battery_percent);
    xSemaphoreGiveRecursive(lvgl_mux);
}

void ui_update_datetime(const char *time_text, const char *date_text)
{
    if (lvgl_mux == NULL ||
        xSemaphoreTakeRecursive(lvgl_mux, pdMS_TO_TICKS(10)) != pdTRUE) {
        return;
    }

    ui_home_set_datetime(time_text, date_text);
    ui_components_set_header_time(time_text);
    ui_settings_set_datetime(time_text, date_text);
    xSemaphoreGiveRecursive(lvgl_mux);
}

bool ui_time_format_is_24_hour(void)
{
    return atomic_load(&time_format_24_hour);
}
