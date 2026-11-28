#ifndef BLE_TELEMETRY_H
#define BLE_TELEMETRY_H

#include <stdint.h>
#include "esp_err.h"
#include "sensor_hub.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BLE_TELEMETRY_STATE_STOPPED,
    BLE_TELEMETRY_STATE_ADVERTISING,
    BLE_TELEMETRY_STATE_CONNECTED
} ble_telemetry_state_t;

typedef void (*ble_telemetry_state_cb_t)(ble_telemetry_state_t state);

esp_err_t ble_telemetry_init(void);
void ble_telemetry_set_state_callback(ble_telemetry_state_cb_t callback);
bool ble_telemetry_is_connected(void);
void ble_telemetry_start(void);
void ble_telemetry_stop(void);
void ble_telemetry_notify_readings(const sensor_readings_t *readings);
void ble_telemetry_notify_step_count(uint32_t step_count);
void ble_telemetry_notify_sos_status(bool active);
void ble_telemetry_notify_voice_text(const char *text);
void ble_telemetry_sync_symptom_journal(void);

#ifdef __cplusplus
}
#endif

#endif // BLE_TELEMETRY_H
