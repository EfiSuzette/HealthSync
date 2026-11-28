#ifndef UI_VOICE_H
#define UI_VOICE_H

#include "lvgl.h"
#include "ui_components.h"

lv_obj_t *ui_voice_create(
    ui_event_cb_t gesture_back_callback);

void ui_voice_refresh(void);

#endif
