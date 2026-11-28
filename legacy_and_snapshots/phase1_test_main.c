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

static const char *TAG = "PHASE1_TEST";

#define TCA9554_I2C_ADDR         0x20
#define TCA9554_REG_OUTPUT       0x01
#define TCA9554_REG_CONFIG       0x03

/**
 * @brief Power-cycle display and touch rails via TCA9554
 */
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

void app_main(void)
{
    // Step 1: Initialize unified BSP I2C bus
    ESP_LOGI(TAG, "Initializing BSP I2C bus...");
    ESP_ERROR_CHECK(bsp_i2c_init());
    i2c_master_bus_handle_t i2c_bus = bsp_i2c_get_handle();

    // Step 2: Power cycle peripherals
    power_cycle_peripherals(i2c_bus);

    // Step 3: Initialize Display Panel
    esp_lcd_panel_handle_t panel_handle = NULL;
    esp_lcd_panel_io_handle_t io_handle = NULL;

    bsp_display_config_t disp_config = {
        .max_transfer_sz = 368 * 20 * sizeof(uint16_t),
    };

    ESP_LOGI(TAG, "Initializing BSP Display...");
    ESP_ERROR_CHECK(bsp_display_new(&disp_config, &panel_handle, &io_handle));

    // Apply 16-column gap offset
    esp_lcd_panel_set_gap(panel_handle, 16, 0);

    // Prepare Dimmed Red Line Buffer (~15% intensity: RGB565 0x3000)
    const uint32_t buf_h = 20;
    const uint32_t buf_pixels = 368 * buf_h;
    size_t buf_bytes = buf_pixels * sizeof(uint16_t);

    uint16_t *line_buf = (uint16_t *)heap_caps_malloc(buf_bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    assert(line_buf != NULL);

    // 0x3000 is dimmed Red in RGB565 (byte-swapped for SH8601 QSPI format)
    uint16_t dim_red_swapped = __builtin_bswap16(0x3000); 
    for (size_t i = 0; i < buf_pixels; i++) {
        line_buf[i] = dim_red_swapped;
    }

    // Step 4: Touch Controller Init
    esp_lcd_panel_io_handle_t touch_io_handle = NULL;
    esp_lcd_panel_io_i2c_config_t touch_io_config = ESP_LCD_TOUCH_IO_I2C_CST816S_CONFIG();
    touch_io_config.scl_speed_hz = 100000;

    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(i2c_bus, &touch_io_config, &touch_io_handle));

    esp_lcd_touch_config_t touch_cfg = {
        .x_max = 368,
        .y_max = 448,
        .rst_gpio_num = GPIO_NUM_NC,
        .int_gpio_num = GPIO_NUM_21,
        .levels = { .reset = 0, .interrupt = 0 },
        .flags = { .swap_xy = 0, .mirror_x = 0, .mirror_y = 0 },
    };

    esp_lcd_touch_handle_t touch_handle = NULL;
    ESP_ERROR_CHECK(esp_lcd_touch_new_i2c_cst816s(touch_io_handle, &touch_cfg, &touch_handle));

    ESP_LOGI(TAG, "Initialization complete. Entering continuous refresh and touch poll loop...");

    // Diagnostic loop
    esp_lcd_touch_point_data_t touch_points[1];
    uint8_t touch_cnt = 0;

    while (1) {
        // Continuous display refresh
        for (int y = 0; y < 448; y += buf_h) {
            int end_y = y + buf_h;
            if (end_y > 448) end_y = 448;
            esp_lcd_panel_draw_bitmap(panel_handle, 0, y, 368, end_y, line_buf);
        }

        // Poll touch coordinates
        if (touch_handle != NULL) {
            esp_lcd_touch_read_data(touch_handle);
            esp_err_t err = esp_lcd_touch_get_data(touch_handle, touch_points, &touch_cnt, 1);

            if (err == ESP_OK && touch_cnt > 0) {
                ESP_LOGI(TAG, "Touch Detected -> X: %d, Y: %d", touch_points[0].x, touch_points[0].y);
            }
        }

        vTaskDelay(pdMS_TO_TICKS(33));
    }
}