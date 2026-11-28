#ifndef BATTERY_MONITOR_H
#define BATTERY_MONITOR_H

#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t battery_monitor_init(i2c_master_bus_handle_t i2c_bus);

#ifdef __cplusplus
}
#endif

#endif
