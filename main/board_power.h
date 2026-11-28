#ifndef BOARD_POWER_H
#define BOARD_POWER_H

#include "esp_err.h"
#include "driver/i2c_master.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Power-cycles peripheral lines (display/touch) via TCA9554 GPIO expander.
 */
esp_err_t power_cycle_peripherals(i2c_master_bus_handle_t bus_handle);

esp_err_t board_display_set_brightness(uint8_t brightness_percent);
esp_err_t board_display_sleep(void);
esp_err_t board_display_wake(uint8_t brightness_percent);

#ifdef __cplusplus
}
#endif

#endif // BOARD_POWER_H
