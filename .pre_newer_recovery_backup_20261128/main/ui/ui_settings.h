#ifndef UI_SETTINGS_H
#define UI_SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

#include "ui_components.h"
#include "ui_types.h"

typedef void (*ui_brightness_changed_cb_t)(uint8_t percent, bool persist);
typedef void (*ui_display_timeout_changed_cb_t)(uint32_t timeout_seconds);
typedef void (*ui_time_format_changed_cb_t)(bool use_24_hour);

lv_obj_t *ui_settings_create(
    ui_event_cb_t gesture_back_callback,
    ui_event_cb_t open_bluetooth_callback,
    ui_event_cb_t open_display_callback,
    ui_event_cb_t open_datetime_callback,
    ui_event_cb_t open_device_info_callback);

lv_obj_t *ui_settings_create_bluetooth(
    ui_event_cb_t gesture_back_callback,
    ui_event_cb_t ble_toggle_callback);
lv_obj_t *ui_settings_create_display(
    ui_event_cb_t gesture_back_callback,
    ui_brightness_changed_cb_t brightness_callback,
    uint8_t initial_brightness,
    ui_display_timeout_changed_cb_t timeout_callback,
    uint32_t initial_timeout_seconds);
lv_obj_t *ui_settings_create_datetime(
    ui_event_cb_t gesture_back_callback,
    bool initial_24_hour,
    ui_time_format_changed_cb_t time_format_callback);
lv_obj_t *ui_settings_create_device_info(
    ui_event_cb_t gesture_back_callback,
    const char *version);

void ui_settings_set_ble_state(ble_ui_state_t state);
void ui_settings_set_brightness(uint8_t percent);
void ui_settings_set_display_timeout(uint32_t timeout_seconds);
void ui_settings_set_datetime(const char *time_text, const char *date_text);
void ui_settings_set_time_format(bool use_24_hour);

#endif
