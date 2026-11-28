#ifndef SENSOR_MONITOR_H
#define SENSOR_MONITOR_H

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Starts a dedicated FreeRTOS task that periodically retrieves the latest
 *        MAX30102 RED and IR raw counts from sensor_hub and logs CSV-formatted output
 *        at ~10 Hz (every 100 ms).
 * 
 *        Guards against printing invalid/uninitialized zero readings prior to the
 *        first successful sensor_task acquisition cycle.
 */
void start_sensor_monitor_task(void);

#ifdef __cplusplus
}
#endif

#endif // SENSOR_MONITOR_H