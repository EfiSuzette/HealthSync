#ifndef UI_TEMPERATURE_H
#define UI_TEMPERATURE_H

#include "lvgl.h"
#include "ui_components.h"

lv_obj_t *ui_temperature_create(
    ui_event_cb_t back_callback,
    ui_event_cb_t gesture_back_callback);

void ui_temperature_update(float temp_c);

#endif