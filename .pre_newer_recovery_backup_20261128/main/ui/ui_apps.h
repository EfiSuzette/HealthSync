#ifndef UI_APPS_H
#define UI_APPS_H

#include "ui_components.h"

typedef struct {
    ui_event_cb_t open_ppg;
    ui_event_cb_t open_temperature;
    ui_event_cb_t open_motion;
    ui_event_cb_t open_sos;
    ui_event_cb_t open_voice;
    ui_event_cb_t open_settings;
} ui_apps_navigation_t;

lv_obj_t *ui_apps_create(
    const ui_apps_navigation_t *navigation,
    ui_event_cb_t gesture_callback);

#endif
