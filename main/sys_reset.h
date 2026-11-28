#ifndef SYS_RESET_H
#define SYS_RESET_H

#include "esp_err.h"

/**
 * @brief Configures GPIO0 (BOOT button) as a dedicated software reset trigger.
 * 
 * Attaches a falling-edge ISR handler to GPIO0 that invokes esp_restart().
 * Operates purely on GPIO interrupts without I2C or PMIC driver dependencies.
 * 
 * @return ESP_OK on success, or appropriate esp_err_t failure code.
 */
esp_err_t sys_reset_btn_init(void);

#endif // SYS_RESET_H