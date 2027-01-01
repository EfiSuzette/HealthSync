#ifndef UI_VOICE_H
#define UI_VOICE_H

#include <stdbool.h>
#include "lvgl.h"
#include "ui_components.h"

lv_obj_t *ui_voice_create(
    ui_event_cb_t gesture_back_callback,
    ui_event_cb_t return_to_apps_callback,
    ui_event_cb_t open_bluetooth_settings_callback,
    ui_event_cb_t screen_unload_callback);
bool ui_voice_back_gesture_allowed(void);
void ui_voice_refresh(void);

#endif
