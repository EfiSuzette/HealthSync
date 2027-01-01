#ifndef UI_HOME_H
#define UI_HOME_H

#include "ui_components.h"
#include "ui_types.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    ui_event_cb_t open_settings;
    ui_event_cb_t open_ppg;
    ui_event_cb_t open_motion;
    ui_event_cb_t open_temperature;
    ui_event_cb_t open_sos;
    ui_event_cb_t open_apps;
} ui_home_navigation_t;

lv_obj_t *ui_home_create(const ui_home_navigation_t *navigation);
void ui_home_set_steps(uint32_t step_count);
void ui_home_set_ble_state(ble_ui_state_t state);
void ui_home_set_battery_state(
    bool battery_present,
    bool usb_present,
    bool charging,
    uint8_t battery_percent);
void ui_home_set_sos_available(bool available);

void ui_home_set_vitals(
    float temp_c,
    bool temp_valid,
    uint16_t heart_rate_bpm,
    bool heart_rate_valid,
    uint8_t spo2_percent,
    bool spo2_valid);
void ui_home_set_temperature(float temp_c, bool temp_valid);

void ui_home_set_datetime(const char *time_text, const char *date_text);

#endif
