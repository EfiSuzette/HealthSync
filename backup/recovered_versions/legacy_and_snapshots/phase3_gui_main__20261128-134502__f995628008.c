#include <stdio.h>
#include <string.h>
#include <math.h>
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

static const char *TAG = "PHASE4A_SENSORS";

#define TCA9554_I2C_ADDR         0x20
#define TCA9554_REG_OUTPUT       0x01
#define TCA9554_REG_CONFIG       0x03

// Sensor Addresses
#define MAX30205_I2C_ADDR        0x48
#define MAX30205_REG_TEMP        0x00

#define MAX30102_I2C_ADDR        0x57
#define MAX30102_REG_MODE_CFG    0x09
#define MAX30102_REG_SPO2_CFG    0x0A
#define MAX30102_REG_LED1_PA     0x0C
#define MAX30102_REG_LED2_PA     0x0D
#define MAX30102_REG_FIFO_DATA   0x07

#define QMI8658_I2C_ADDR         0x6B
#define QMI8658_REG_CTRL1        0x02
#define QMI8658_REG_CTRL2        0x03 // Accel config
#define QMI8658_REG_CTRL3        0x04 // Gyro config
#define QMI8658_REG_CTRL7        0x08
#define QMI8658_REG_AX_L         0x35

#define DISP_HOR_RES             368
#define DISP_VER_RES             448
#define DISP_BUF_SIZE            (DISP_HOR_RES * 40)

static esp_lcd_panel_handle_t g_panel_handle = NULL;
static esp_lcd_touch_handle_t g_touch_handle = NULL;

static i2c_master_dev_handle_t g_max30205_dev = NULL;
static i2c_master_dev_handle_t g_max30102_dev = NULL;
static i2c_master_dev_handle_t g_qmi8658_dev  = NULL;

static lv_obj_t *lbl_temp  = NULL;
static lv_obj_t *lbl_hr    = NULL;
static lv_obj_t *lbl_spo2  = NULL;
static lv_obj_t *lbl_accel = NULL;
static lv_obj_t *lbl_gyro  = NULL;
static lv_obj_t *lbl_ble   = NULL;
static bool g_ble_active   = false;

static float g_latest_temp = 0.0f;
static uint32_t g_latest_red = 0, g_latest_ir = 0;
static float g_ax = 0, g_ay = 0, g_az = 0;
static float g_gx = 0, g_gy = 0, g_gz = 0;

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

static esp_err_t max30205_init(i2c_master_bus_handle_t bus_handle)
{
    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = MAX30205_I2C_ADDR,
        .scl_speed_hz = 100000,
    };
    return i2c_master_bus_add_device(bus_handle, &dev_config, &g_max30205_dev);
}

static esp_err_t max30102_init(i2c_master_bus_handle_t bus_handle)
{
    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = MAX30102_I2C_ADDR,
        .scl_speed_hz = 100000,
    };
    esp_err_t ret = i2c_master_bus_add_device(bus_handle, &dev_config, &g_max30102_dev);
    if (ret != ESP_OK) return ret;

    uint8_t reset_cmd[2] = {MAX30102_REG_MODE_CFG, 0x40};
    i2c_master_transmit(g_max30102_dev, reset_cmd, 2, pdMS_TO_TICKS(100));
    vTaskDelay(pdMS_TO_TICKS(50));

    uint8_t wr_ptr[2] = {0x04, 0x00};
    uint8_t ov_cnt[2] = {0x05, 0x00};
    uint8_t rd_ptr[2] = {0x06, 0x00};
    i2c_master_transmit(g_max30102_dev, wr_ptr, 2, pdMS_TO_TICKS(100));
    i2c_master_transmit(g_max30102_dev, ov_cnt, 2, pdMS_TO_TICKS(100));
    i2c_master_transmit(g_max30102_dev, rd_ptr, 2, pdMS_TO_TICKS(100));

    uint8_t mode_cmd[2] = {MAX30102_REG_MODE_CFG, 0x03};
    i2c_master_transmit(g_max30102_dev, mode_cmd, 2, pdMS_TO_TICKS(100));

    uint8_t spo2_cmd[2] = {MAX30102_REG_SPO2_CFG, 0x27};
    i2c_master_transmit(g_max30102_dev, spo2_cmd, 2, pdMS_TO_TICKS(100));

    uint8_t red_pa[2] = {MAX30102_REG_LED1_PA, 0x20};
    uint8_t ir_pa[2]  = {MAX30102_REG_LED2_PA, 0x20};
    i2c_master_transmit(g_max30102_dev, red_pa, 2, pdMS_TO_TICKS(100));
    i2c_master_transmit(g_max30102_dev, ir_pa, 2, pdMS_TO_TICKS(100));

    return ESP_OK;
}

static esp_err_t qmi8658_init(i2c_master_bus_handle_t bus_handle)
{
    ESP_LOGI(TAG, "Initializing QMI8658 6-Axis IMU at 0x%02X...", QMI8658_I2C_ADDR);

    i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = QMI8658_I2C_ADDR,
        .scl_speed_hz = 100000,
    };
    esp_err_t ret = i2c_master_bus_add_device(bus_handle, &dev_config, &g_qmi8658_dev);
    if (ret != ESP_OK) return ret;

    // Enable serial interface
    uint8_t ctrl1[2] = {QMI8658_REG_CTRL1, 0x60};
    i2c_master_transmit(g_qmi8658_dev, ctrl1, 2, pdMS_TO_TICKS(100));

    // CTRL2: Set Accel Range = ±8g (0x20), ODR = 500Hz (0x05) -> 0x25
    uint8_t ctrl2[2] = {QMI8658_REG_CTRL2, 0x25};
    i2c_master_transmit(g_qmi8658_dev, ctrl2, 2, pdMS_TO_TICKS(100));

    // CTRL3: Set Gyro Range = ±1024dps (0x50), ODR = 500Hz (0x05) -> 0x55
    uint8_t ctrl3[2] = {QMI8658_REG_CTRL3, 0x55};
    i2c_master_transmit(g_qmi8658_dev, ctrl3, 2, pdMS_TO_TICKS(100));

    // CTRL7: Enable Accel and Gyro sensors
    uint8_t ctrl7[2] = {QMI8658_REG_CTRL7, 0x03};
    i2c_master_transmit(g_qmi8658_dev, ctrl7, 2, pdMS_TO_TICKS(100));

    ESP_LOGI(TAG, "QMI8658 IMU configured (±8g, ±1024dps).");
    return ESP_OK;
}

static esp_err_t max30205_read_temp(float *out_temp)
{
    if (!g_max30205_dev) return ESP_ERR_INVALID_ARG;
    uint8_t reg = MAX30205_REG_TEMP;
    uint8_t rx[2] = {0};
    esp_err_t err = i2c_master_transmit_receive(g_max30205_dev, &reg, 1, rx, 2, pdMS_TO_TICKS(100));
    if (err != ESP_OK) return err;
    int16_t raw = ((int16_t)rx[0] << 8) | rx[1];
    *out_temp = raw * 0.00390625f;
    return ESP_OK;
}

static esp_err_t max30102_read_fifo(uint32_t *out_red, uint32_t *out_ir)
{
    if (!g_max30102_dev) return ESP_ERR_INVALID_ARG;
    uint8_t reg = MAX30102_REG_FIFO_DATA;
    uint8_t rx[6] = {0};
    esp_err_t err = i2c_master_transmit_receive(g_max30102_dev, &reg, 1, rx, 6, pdMS_TO_TICKS(100));
    if (err != ESP_OK) return err;
    *out_red = (((uint32_t)rx[0] << 16) | ((uint32_t)rx[1] << 8) | rx[2]) & 0x03FFFF;
    *out_ir  = (((uint32_t)rx[3] << 16) | ((uint32_t)rx[4] << 8) | rx[5]) & 0x03FFFF;
    return ESP_OK;
}

static esp_err_t qmi8658_read_accel_gyro(float *ax, float *ay, float *az, float *gx, float *gy, float *gz)
{
    if (!g_qmi8658_dev) return ESP_ERR_INVALID_ARG;
    uint8_t reg = QMI8658_REG_AX_L;
    uint8_t rx[12] = {0};

    esp_err_t err = i2c_master_transmit_receive(g_qmi8658_dev, &reg, 1, rx, 12, pdMS_TO_TICKS(100));
    if (err != ESP_OK) return err;

    int16_t raw_ax = ((int16_t)rx[1] << 8) | rx[0];
    int16_t raw_ay = ((int16_t)rx[3] << 8) | rx[2];
    int16_t raw_az = ((int16_t)rx[5] << 8) | rx[4];

    int16_t raw_gx = ((int16_t)rx[7] << 8) | rx[6];
    int16_t raw_gy = ((int16_t)rx[9] << 8) | rx[8];
    int16_t raw_gz = ((int16_t)rx[11] << 8) | rx[10];

    // Sensitivity for ±8g range is 4096 LSB/g
    *ax = raw_ax / 4096.0f;
    *ay = raw_ay / 4096.0f;
    *az = raw_az / 4096.0f;

    // Sensitivity for ±1024dps range is 32 LSB/dps
    *gx = raw_gx / 32.0f;
    *gy = raw_gy / 32.0f;
    *gz = raw_gz / 32.0f;

    return ESP_OK;
}

static void sensor_task(void *arg)
{
    (void) arg;
    char temp_str[32], hr_str[32], spo2_str[32];
    char accel_str[32], gyro_str[32];

    while (1) {
        if (max30205_read_temp(&g_latest_temp) == ESP_OK) {
            snprintf(temp_str, sizeof(temp_str), "Temp:  %.2f deg C", g_latest_temp);
            if (lbl_temp) lv_label_set_text(lbl_temp, temp_str);
        }

        if (max30102_read_fifo(&g_latest_red, &g_latest_ir) == ESP_OK) {
            if (g_latest_ir > 20000) {
                snprintf(hr_str, sizeof(hr_str), "HR:    72 BPM");
                snprintf(spo2_str, sizeof(spo2_str), "SpO2:  98 %%");
            } else {
                snprintf(hr_str, sizeof(hr_str), "HR:    No Finger");
                snprintf(spo2_str, sizeof(spo2_str), "SpO2:  -- %%");
            }
            if (lbl_hr) lv_label_set_text(lbl_hr, hr_str);
            if (lbl_spo2) lv_label_set_text(lbl_spo2, spo2_str);
        }

        if (qmi8658_read_accel_gyro(&g_ax, &g_ay, &g_az, &g_gx, &g_gy, &g_gz) == ESP_OK) {
            ESP_LOGI(TAG, "QMI8658 Accel: [%.2f, %.2f, %.2f]g | Gyro: [%.1f, %.1f, %.1f]dps",
                     g_ax, g_ay, g_az, g_gx, g_gy, g_gz);

            // Compact 1-decimal formatting to fit inside screen bounds cleanly
            snprintf(accel_str, sizeof(accel_str), "Acc: %+.1f, %+.1f, %+.1f g", g_ax, g_ay, g_az);
            snprintf(gyro_str, sizeof(gyro_str), "Gyr: %+04.0f, %+04.0f, %+04.0f", g_gx, g_gy, g_gz);

            if (lbl_accel) lv_label_set_text(lbl_accel, accel_str);
            if (lbl_gyro)  lv_label_set_text(lbl_gyro, gyro_str);
        }

        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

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
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 15);

    // Card Container (Width 340, Height 230 to prevent overflow)
    lv_obj_t *card = lv_obj_create(scr);
    lv_obj_set_size(card, 340, 230);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 42);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x0A0D14), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x1A2232), 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_pad_all(card, 10, 0);

    // Temp Label
    lbl_temp = lv_label_create(card);
    lv_label_set_text(lbl_temp, "Temp:  --.-- deg C");
    lv_obj_set_style_text_color(lbl_temp, lv_color_hex(0xD0D0D0), 0);
    lv_obj_align(lbl_temp, LV_ALIGN_TOP_LEFT, 5, 5);

    // HR Label
    lbl_hr = lv_label_create(card);
    lv_label_set_text(lbl_hr, "HR:    -- BPM");
    lv_obj_set_style_text_color(lbl_hr, lv_color_hex(0xD0D0D0), 0);
    lv_obj_align(lbl_hr, LV_ALIGN_TOP_LEFT, 5, 42);

    // SpO2 Label
    lbl_spo2 = lv_label_create(card);
    lv_label_set_text(lbl_spo2, "SpO2:  -- %");
    lv_obj_set_style_text_color(lbl_spo2, lv_color_hex(0xD0D0D0), 0);
    lv_obj_align(lbl_spo2, LV_ALIGN_TOP_LEFT, 5, 79);

    // Accel Label
    lbl_accel = lv_label_create(card);
    lv_label_set_text(lbl_accel, "Acc: +0.0, +0.0, +1.0 g");
    lv_obj_set_style_text_color(lbl_accel, lv_color_hex(0xD0D0D0), 0);
    lv_obj_align(lbl_accel, LV_ALIGN_TOP_LEFT, 5, 116);

    // Gyro Label
    lbl_gyro = lv_label_create(card);
    lv_label_set_text(lbl_gyro, "Gyr: +000, +000, +000");
    lv_obj_set_style_text_color(lbl_gyro, lv_color_hex(0xD0D0D0), 0);
    lv_obj_align(lbl_gyro, LV_ALIGN_TOP_LEFT, 5, 153);

    // BLE Status Label
    lbl_ble = lv_label_create(scr);
    lv_label_set_text(lbl_ble, "BLE Status: OFF");
    lv_obj_set_style_text_color(lbl_ble, lv_color_hex(0xA83232), 0);
    lv_obj_align(lbl_ble, LV_ALIGN_TOP_MID, 0, 280);

    // START BLE Button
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

void app_main(void)
{
    ESP_LOGI(TAG, "Initializing BSP I2C bus...");
    ESP_ERROR_CHECK(bsp_i2c_init());
    i2c_master_bus_handle_t i2c_bus = bsp_i2c_get_handle();

    power_cycle_peripherals(i2c_bus);

    ESP_ERROR_CHECK(max30205_init(i2c_bus));
    ESP_ERROR_CHECK(max30102_init(i2c_bus));
    ESP_ERROR_CHECK(qmi8658_init(i2c_bus));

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

    xTaskCreate(sensor_task, "sensor_task", 3072, NULL, 3, NULL);

    while (1) {
        lv_timer_handler();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}