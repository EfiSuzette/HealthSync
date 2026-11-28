#include "ui_manager.h"
#include "ble_telemetry.h"
#include "bsp/esp32_s3_touch_amoled_1_8.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_touch.h"
#include "esp_lcd_touch_cst816s.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"
#include <stdio.h>

static const char *TAG = "UI_MANAGER";

#define DISP_HOR_RES  368
#define DISP_VER_RES  448
#define DISP_BUF_SIZE (DISP_HOR_RES * 40)

static esp_lcd_panel_handle_t g_panel_handle = NULL;
static esp_lcd_touch_handle_t g_touch_handle = NULL;

static lv_obj_t *lbl_temp  = NULL;
static lv_obj_t *lbl_red   = NULL;
static lv_obj_t *lbl_ir    = NULL;
static lv_obj_t *lbl_accel = NULL;
static lv_obj_t *lbl_gyro  = NULL;
static lv_obj_t *lbl_ble   = NULL;
static bool g_ble_active   = false;

static void lvgl_flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_map)
{
    esp_lcd_panel_draw_bitmap(g_panel_handle, area->x1, area->y1, area->x2 + 1, area->y2 + 1, color_map);
    lv_disp_flush_ready(drv);
}

static void lvgl_touch_cb(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    esp_lcd_touch_point_data_t touch_points[1];
    uint8_t touch_cnt = 0;
    esp_lcd_touch_read_data(g_touch_handle);
    esp_err_t err = esp_lcd_touch_get_data(g_touch_handle, touch_points, &touch_cnt, 1);

    if (err == ESP_OK && touch_cnt > 0) {
        data->point.x = touch_points[0].x;
        data->point.y = touch_points[0].y;
        data->state = LV_INDEV_STATE_PR;
    } else {
        data->state = LV_INDEV_STATE_REL;
    }
}

static void lvgl_tick_task(void *arg)
{
    (void) arg;
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(10));
        lv_tick_inc(10);
    }
}

static void btn_ble_toggle_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        lv_obj_t *btn = lv_event_get_target(e);
        lv_obj_t *lbl_btn = lv_obj_get_child(btn, 0);

        g_ble_active = !g_ble_active;

        if (g_ble_active) {
            lv_label_set_text(lbl_ble, "BLE Status: ADVERTISING");
            lv_obj_set_style_text_color(lbl_ble, lv_color_hex(0x00A884), 0);
            lv_label_set_text(lbl_btn, "STOP BLE");
            lv_obj_set_style_bg_color(btn, lv_color_hex(0xA83232), 0);
            ble_telemetry_start();
        } else {
            lv_label_set_text(lbl_ble, "BLE Status: OFF");
            lv_obj_set_style_text_color(lbl_ble, lv_color_hex(0xA83232), 0);
            lv_label_set_text(lbl_btn, "START BLE");
            lv_obj_set_style_bg_color(btn, lv_color_hex(0x1A4B84), 0);
            ble_telemetry_stop();
        }
    }
}

static void create_home_screen(void)
{
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "HEALTHSYNC WATCH");
    lv_obj_set_style_text_color(title, lv_color_hex(0x00A884), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 15);

    lv_obj_t *card = lv_obj_create(scr);
    lv_obj_set_size(card, 340, 230);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 42);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x0A0D14), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x1A2232), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_pad_all(card, 10, 0);

    lbl_temp = lv_label_create(card);
    lv_label_set_text(lbl_temp, "Temp:  --.-- deg C");
    lv_obj_set_style_text_color(lbl_temp, lv_color_hex(0xD0D0D0), 0);
    lv_obj_align(lbl_temp, LV_ALIGN_TOP_LEFT, 5, 5);

    lbl_red = lv_label_create(card);
    lv_label_set_text(lbl_red, "Red:   ------");
    lv_obj_set_style_text_color(lbl_red, lv_color_hex(0xD0D0D0), 0);
    lv_obj_align(lbl_red, LV_ALIGN_TOP_LEFT, 5, 42);

    lbl_ir = lv_label_create(card);
    lv_label_set_text(lbl_ir, "IR:    ------");
    lv_obj_set_style_text_color(lbl_ir, lv_color_hex(0xD0D0D0), 0);
    lv_obj_align(lbl_ir, LV_ALIGN_TOP_LEFT, 5, 79);

    lbl_accel = lv_label_create(card);
    lv_label_set_text(lbl_accel, "Acc: +0.000, +0.000, +1.000 g");
    lv_obj_set_style_text_color(lbl_accel, lv_color_hex(0xD0D0D0), 0);
    lv_obj_align(lbl_accel, LV_ALIGN_TOP_LEFT, 5, 116);

    lbl_gyro = lv_label_create(card);
    lv_label_set_text(lbl_gyro, "Gyr: +0.00, +0.00, +0.00 dps");
    lv_obj_set_style_text_color(lbl_gyro, lv_color_hex(0xD0D0D0), 0);
    lv_obj_align(lbl_gyro, LV_ALIGN_TOP_LEFT, 5, 153);

    lbl_ble = lv_label_create(scr);
    lv_label_set_text(lbl_ble, "BLE Status: OFF");
    lv_obj_set_style_text_color(lbl_ble, lv_color_hex(0xA83232), 0);
    lv_obj_align(lbl_ble, LV_ALIGN_TOP_MID, 0, 280);

    lv_obj_t *btn_ble = lv_btn_create(scr);
    lv_obj_set_size(btn_ble, 300, 100);
    lv_obj_align(btn_ble, LV_ALIGN_BOTTOM_MID, 0, -10);
    lv_obj_set_style_bg_color(btn_ble, lv_color_hex(0x1A4B84), 0);
    lv_obj_set_style_bg_color(btn_ble, lv_color_hex(0x2A6BC4), LV_STATE_PRESSED);
    lv_obj_set_style_radius(btn_ble, 16, 0);

    lv_obj_t *lbl_btn = lv_label_create(btn_ble);
    lv_label_set_text(lbl_btn, "START BLE");
    lv_obj_set_style_text_color(lbl_btn, lv_color_white(), 0);
    lv_obj_center(lbl_btn);

    lv_obj_add_event_cb(btn_ble, btn_ble_toggle_cb, LV_EVENT_CLICKED, NULL);
}

esp_err_t ui_manager_init(i2c_master_bus_handle_t i2c_bus)
{
    esp_lcd_panel_io_handle_t io_handle = NULL;
    bsp_display_config_t disp_config = { .max_transfer_sz = DISP_HOR_RES * 40 * sizeof(uint16_t) };
    bsp_display_new(&disp_config, &g_panel_handle, &io_handle);
    esp_lcd_panel_set_gap(g_panel_handle, 16, 0);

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

    lv_init();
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

    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = lvgl_touch_cb;
    lv_indev_drv_register(&indev_drv);

    xTaskCreate(lvgl_tick_task, "lvgl_tick", 2048, NULL, 5, NULL);
    create_home_screen();

    return ESP_OK;
}

void ui_update_sensor_readings(const sensor_readings_t *readings)
{
    if (!readings) return;

    char temp_str[64], red_str[64], ir_str[64], accel_str[64], gyro_str[64];

    snprintf(temp_str, sizeof(temp_str), "Temp:  %.2f deg C", readings->temp_c);
    snprintf(red_str,  sizeof(red_str),  "Red:   %lu", (unsigned long)readings->red_cnt);
    snprintf(ir_str,   sizeof(ir_str),   "IR:    %lu", (unsigned long)readings->ir_cnt);
    snprintf(accel_str, sizeof(accel_str), "Acc: %+.3f, %+.3f, %+.3f g", readings->accel_x, readings->accel_y, readings->accel_z);
    snprintf(gyro_str,  sizeof(gyro_str),  "Gyr: %+.2f, %+.2f, %+.2f dps", readings->gyro_x, readings->gyro_y, readings->gyro_z);

    if (lbl_temp)  lv_label_set_text(lbl_temp, temp_str);
    if (lbl_red)   lv_label_set_text(lbl_red, red_str);
    if (lbl_ir)    lv_label_set_text(lbl_ir, ir_str);
    if (lbl_accel) lv_label_set_text(lbl_accel, accel_str);
    if (lbl_gyro)  lv_label_set_text(lbl_gyro, gyro_str);
}
