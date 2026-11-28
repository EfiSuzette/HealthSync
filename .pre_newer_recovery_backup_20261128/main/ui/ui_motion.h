#ifndef UI_MOTION_H
#define UI_MOTION_H

#include "lvgl.h"
#include "sensor_hub.h"
#include "ui_components.h"

lv_obj_t *ui_motion_create(
    ui_event_cb_t back_callback,
    ui_event_cb_t gesture_back_callback);

void ui_motion_update(const sensor_readings_t *readings);

#endif