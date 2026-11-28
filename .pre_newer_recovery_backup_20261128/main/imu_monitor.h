#ifndef IMU_MONITOR_H
#define IMU_MONITOR_H

#include "esp_err.h"

/**
 * @brief Starts a dedicated FreeRTOS task that periodically prints
 *        QMI8658 accelerometer and gyroscope readings to the Serial Monitor.
 */
void start_imu_monitor_task(void);

#endif // IMU_MONITOR_H