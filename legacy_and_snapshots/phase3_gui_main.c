#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "driver/i2c_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"

#include "esp_lcd_touch.h"
#include "esp_lcd_touch_cst816s.h"

#include "bsp/esp32_s3_touch_amoled_1_8.h"

#include "lvgl.h"

static const char *TAG = "PHASE3_GUI";

#define TCA9554_I2C_ADDR         0x20
#define TCA9554_REG_OUTPUT       0x01
#define TCA9554_REG_CONFIG       0x03

#define DISP_HOR_RES             368
#define DISP_VER_RES             448
#define DISP_BUF_SIZE            (DISP_HOR_RES * 40)

static esp_lcd_panel_handle_t g_panel_handle = NULL;
static esp_lcd_touch_handle_t g_touch_handle = NULL;

static lv_obj_t *lbl_temp = NULL;
static lv_obj_t *lbl_hr = NULL;
static lv_obj_t *lbl_spo2 = NULL;
static lv_obj_t *lbl_ble = NULL;
static bool g_ble_active = false;

static void power_cycle_peripherals(i2c_master_bus_handle_t bus_handle)
{
    ESP_LOGI(TAG, "Power-cycling display and touch via TCA9554...");

    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = TCA9554_I2C_ADDR,
        .scl_speed_hz = 100000,
    };
    i2c_master_dev_handle_t dev_handle;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus_handle, &dev_config, &dev_handle));

    uint8_t write_buf[2];

    write_buf[0] = TCA9554_REG_CONFIG;
    write_buf[1] = 0xF8;
    i2c_master_transmit(dev_handle, write_buf, 2, pdMS_TO_TICKS(100));

    write_buf[0] = TCA9554_REG_OUTPUT;
    write_buf[1] = 0xF8;
    i2c_master_transmit(dev_handle, write_buf, 2, pdMS_TO_TICKS(100));
    vTaskDelay(pdMS_TO_TICKS(100));

    write_buf[1] = 0xFF;
    i2c_master_transmit(dev_handle, write_buf, 2, pdMS_TO_TICKS(100));
    vTaskDelay(pdMS_TO_TICKS(200));

    i2c_master_bus_rm_device(dev_handle);
    ESP_LOGI(TAG, "Peripheral power reset complete.");
}

static void lvgl_flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_map)
{
    int offsetx1 = area->x1;
    int offsetx2 = area->x2;
    int offsety1 = area->y1;
    int offsety2 = area->y2;

    esp_lcd_panel_draw_bitmap(g_panel_handle, offsetx1, offsety1, offsetx2 + 1, offsety2 + 1, color_map);

    lv_disp_flush_ready(drv);
}

/**
 * @brief Reliable CST816S Read Callback for LVGL
 */
static void lvgl_touch_cb(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    esp_lcd_touch_point_data_t touch_points[1];
    uint8_t touch_cnt = 0;

    // Direct hardware read
    esp_lcd_touch_read_data(g_touch_handle);
    esp_err_t err = esp_lcd_touch_get_data(g_touch_handle, touch_points, &touch_cnt, 1);

    if (err == ESP_OK && touch_cnt > 0) {
        data->point.x = touch_points[0].x;
        data->point.y = touch_points[0].y;
        data->state = LV_INDEV_STATE_PR;
        ESP_LOGI(TAG, "Touch Detected -> X: %d, Y: %d", data->point.x, data->point.y);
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
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *btn = lv_event_get_target(e);
    lv_obj_t *lbl_btn = lv_obj_get_child(btn, 0);

    if (code == LV_EVENT_CLICKED) {
        g_ble_active = !g_ble_active;

        if (g_ble_active) {
            lv_label_set_text(lbl_ble, "BLE Status: ADVERTISING");
            lv_obj_set_style_text_color(lbl_ble, lv_color_hex(0x00A884), 0);
            lv_label_set_text(lbl_btn, "STOP BLE");
            lv_obj_set_style_bg_color(btn, lv_color_hex(0xA83232), 0);
            ESP_LOGI(TAG, "Touch Button Clicked -> BLE Advertising ON");
        } else {
            lv_label_set_text(lbl_ble, "BLE Status: OFF");
            lv_obj_set_style_text_color(lbl_ble, lv_color_hex(0xA83232), 0);
            lv_label_set_text(lbl_btn, "START BLE");
            lv_obj_set_style_bg_color(btn, lv_color_hex(0x1A4B84), 0);
            ESP_LOGI(TAG, "Touch Button Clicked -> BLE Advertising OFF");
        }
    }
}

static void create_home_screen(void)
{
    lv_obj_t *scr = lv_scr_act();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);

    // Title Header
    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "IDP SMARTWATCH");
    lv_obj_set_style_text_color(title, lv_color_hex(0x00A884), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 20);

    // Sensor Card
    lv_obj_t *card = lv_obj_create(scr);
    lv_obj_set_size(card, 320, 180);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 50);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x0A0D14), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x1A2232), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_pad_all(card, 15, 0);

    lbl_temp = lv_label_create(card);
    lv_label_set_text(lbl_temp, "Temp:  36.3 deg C");
    lv_obj_set_style_text_color(lbl_temp, lv_color_hex(0xD0D0D0), 0);
    lv_obj_align(lbl_temp, LV_ALIGN_TOP_LEFT, 10, 10);

    lbl_hr = lv_label_create(card);
    lv_label_set_text(lbl_hr, "HR:    -- BPM");
    lv_obj_set_style_text_color(lbl_hr, lv_color_hex(0xD0D0D0), 0);
    lv_obj_align(lbl_hr, LV_ALIGN_TOP_LEFT, 10, 50);

    lbl_spo2 = lv_label_create(card);
    lv_label_set_text(lbl_spo2, "SpO2:  -- %");
    lv_obj_set_style_text_color(lbl_spo2, lv_color_hex(0xD0D0D0), 0);
    lv_obj_align(lbl_spo2, LV_ALIGN_TOP_LEFT, 10, 90);

    // BLE Status Label
    lbl_ble = lv_label_create(scr);
    lv_label_set_text(lbl_ble, "BLE Status: OFF");
    lv_obj_set_style_text_color(lbl_ble, lv_color_hex(0xA83232), 0);
    lv_obj_align(lbl_ble, LV_ALIGN_TOP_MID, 0, 245);

    // Enlarged Touch Button (Positioned at Y = 320..430 to cover your touch region)
    lv_obj_t *btn_ble = lv_btn_create(scr);
    lv_obj_set_size(btn_ble, 300, 110);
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

void app_main(void)
{
    ESP_LOGI(TAG, "Initializing BSP I2C bus...");
    ESP_ERROR_CHECK(bsp_i2c_init());
    i2c_master_bus_handle_t i2c_bus = bsp_i2c_get_handle();

    power_cycle_peripherals(i2c_bus);

    esp_lcd_panel_io_handle_t io_handle = NULL;
    bsp_display_config_t disp_config = {
        .max_transfer_sz = DISP_HOR_RES * 40 * sizeof(uint16_t),
    };

    ESP_LOGI(TAG, "Initializing Display Panel...");
    ESP_ERROR_CHECK(bsp_display_new(&disp_config, &g_panel_handle, &io_handle));
    esp_lcd_panel_set_gap(g_panel_handle, 16, 0);

    ESP_LOGI(TAG, "Initializing Touch Controller...");
    esp_lcd_panel_io_handle_t touch_io_handle = NULL;
    esp_lcd_panel_io_i2c_config_t touch_io_config = ESP_LCD_TOUCH_IO_I2C_CST816S_CONFIG();
    touch_io_config.scl_speed_hz = 100000;

    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(i2c_bus, &touch_io_config, &touch_io_handle));

    // Force touch driver into continuous polling mode without relying on interrupt pin flags
    esp_lcd_touch_config_t touch_cfg = {
        .x_max = DISP_HOR_RES,
        .y_max = DISP_VER_RES,
        .rst_gpio_num = GPIO_NUM_NC,
        .int_gpio_num = GPIO_NUM_NC, // Set to NC to force driver into polling mode
        .levels = { .reset = 0, .interrupt = 0 },
        .flags = { .swap_xy = 0, .mirror_x = 0, .mirror_y = 0 },
    };
    ESP_ERROR_CHECK(esp_lcd_touch_new_i2c_cst816s(touch_io_handle, &touch_cfg, &g_touch_handle));

    ESP_LOGI(TAG, "Initializing LVGL...");
    lv_init();

    lv_color_t *buf1 = heap_caps_malloc(DISP_BUF_SIZE * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    lv_color_t *buf2 = heap_caps_malloc(DISP_BUF_SIZE * sizeof(lv_color_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    assert(buf1 != NULL && buf2 != NULL);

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

    ESP_LOGI(TAG, "LVGL setup complete. Running main task handler loop.");

    while (1) {
        lv_timer_handler();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}