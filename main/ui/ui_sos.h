#ifndef UI_SOS_H
#define UI_SOS_H

#include <stdbool.h>

#include "lvgl.h"
#include "sos_manager.h"
#include "ui_components.h"

typedef void (*ui_action_cb_t)(void);

lv_obj_t *ui_sos_create(
    ui_event_cb_t gesture_back_callback,
    ui_action_cb_t refresh_callback,
    ui_action_cb_t return_callback);

void ui_sos_render(bool initialized, sos_state_t state);

#endif
