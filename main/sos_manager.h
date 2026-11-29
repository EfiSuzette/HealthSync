#ifndef SOS_MANAGER_H
#define SOS_MANAGER_H

#include "esp_err.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Prototype Fall Heuristics
#define CONFIG_SOS_FALL_IMPACT_ACCEL_G        2.80f   // Acceleration threshold (g)
#define CONFIG_SOS_FALL_IMPACT_GYRO_DPS       180.0f  // Gyroscope threshold (dps)
#define CONFIG_SOS_FALL_ASSESSMENT_MS         3000    // Post-impact assessment window (ms)
#define CONFIG_SOS_FALL_RECOVERY_SUSTAINED_MS 1000    // Recovery motion duration requirement (ms)
#define CONFIG_SOS_FALL_VARIANCE_THRESHOLD    0.15f   // Acceleration variance threshold (g^2)
#define CONFIG_SOS_CONFIRMATION_COUNTDOWN_MS  15000   // Auto-SOS confirmation window (ms)

typedef enum {
    SOS_STATE_UNINITIALIZED = -1,
    SOS_STATE_IDLE = 0,
    SOS_STATE_MANUAL_CONFIRM_PENDING,
    SOS_STATE_FALL_SUSPECTED,
    SOS_STATE_FALL_CONFIRMATION_PENDING,
    SOS_STATE_ACTIVE_LOCAL
} sos_state_t;

typedef enum {
    SOS_TRIGGER_NONE,
    SOS_TRIGGER_MANUAL,
    SOS_TRIGGER_FALL_DETECTED
} sos_trigger_type_t;

typedef enum {
    SOS_CMD_NONE = 0,
    SOS_CMD_MANUAL_START,
    SOS_CMD_MANUAL_CONFIRM,
    SOS_CMD_FALL_CONFIRM,
    SOS_CMD_CANCEL
} sos_cmd_t;

esp_err_t sos_manager_init(void);
esp_err_t sos_request_manual_activation(void);
esp_err_t sos_confirm_manual_activation(void);
esp_err_t sos_confirm_fall_activation(void);
esp_err_t sos_request_cancel(void);
sos_state_t sos_get_state(void);
sos_trigger_type_t sos_get_trigger_type(void);
uint8_t sos_get_countdown_remaining_sec(void);

#ifdef __cplusplus
}
#endif

#endif // SOS_MANAGER_H
