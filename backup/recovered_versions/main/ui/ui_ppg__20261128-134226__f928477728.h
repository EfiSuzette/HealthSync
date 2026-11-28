#ifndef UI_PPG_H
#define UI_PPG_H

#include "lvgl.h"
#include "sensor_hub.h"
#include "ui_components.h"

lv_obj_t *ui_ppg_create(
    ui_event_cb_t gesture_back_callback);

void ui_ppg_ingest_batch(const ppg_batch_t *batch);
void ui_ppg_update_readings(const sensor_readings_t *readings);
void ui_ppg_discard_samples(void);

#endif
