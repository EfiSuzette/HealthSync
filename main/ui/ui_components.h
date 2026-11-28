#ifndef UI_COMPONENTS_H
#define UI_COMPONENTS_H

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ui_event_cb_t)(lv_event_t *event);

void ui_components_apply_card_style(lv_obj_t *obj);

lv_obj_t *ui_components_create_header_bar(
    lv_obj_t *screen,
    const char *title);

lv_obj_t *ui_components_create_header_bar_at(
    lv_obj_t *screen,
    const char *title,
    lv_coord_t y,
    lv_coord_t height);

void ui_components_set_header_time(const char *time_text);

lv_obj_t *ui_components_create_transparent_hit_area(
    lv_obj_t *screen,
    lv_coord_t x,
    lv_coord_t y,
    lv_coord_t width,
    lv_coord_t height,
    ui_event_cb_t callback);

#ifdef __cplusplus
}
#endif

#endif
