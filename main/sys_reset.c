#include "sys_reset.h"
#include "driver/gpio.h"
#include "esp_system.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "SYS_RESET";

#define BOOT_BUTTON_GPIO GPIO_NUM_0

/**
 * @brief Interrupt service routine for GPIO0 falling edge.
 * 
 * Marked with IRAM_ATTR to ensure the handler remains resident in internal IRAM,
 * permitting safe execution even during active flash erase/write operations.
 */
static void IRAM_ATTR boot_button_isr_handler(void *arg)
{
    (void) arg;
    esp_restart();
}

esp_err_t sys_reset_btn_init(void)
{
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << BOOT_BUTTON_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };

    esp_err_t err = gpio_config(&io_conf);
    if (err != ESP_OK) return err;

    // Safely install ISR service (ignore if BSP or Touch driver already installed it)
    err = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Failed to install GPIO ISR service: %s", esp_err_to_name(err));
        return err;
    }

    // Attach handler specifically to GPIO0
    err = gpio_isr_handler_add(BOOT_BUTTON_GPIO, boot_button_isr_handler, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add GPIO0 ISR handler: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "GPIO0 BOOT button software reset initialized");
    return ESP_OK;
}