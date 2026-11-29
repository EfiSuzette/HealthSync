#include "ui_components.h"

#include <stddef.h>
#include <stdio.h>

#define HEADER_TOP_OFFSET 15
#define MAX_HEADER_TIME_LABELS 10

static lv_obj_t *header_time_labels[MAX_HEADER_TIME_LABELS];
static size_t header_time_label_count;
static char current_header_time[16] = "--:--";

void ui_components_apply_card_style(lv_obj_t *obj)
{
    if (obj == NULL) {
        return;
    }

    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_radius(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(obj, 12, LV_PART_MAIN);
}

lv_obj_t *ui_components_create_transparent_hit_area(
    lv_obj_t *screen,
    lv_coord_t x,
    lv_coord_t y,
    lv_coord_t width,
    lv_coord_t height,
    ui_event_cb_t callback)
{
    if (screen == NULL) {
        return NULL;
    }

    lv_obj_t *hit_area = lv_obj_create(screen);
    lv_obj_clear_flag(hit_area, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(hit_area, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_set_size(hit_area, width, height);
    lv_obj_set_pos(hit_area, x, y);

    lv_obj_set_style_bg_opa(hit_area, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(hit_area, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(hit_area, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(hit_area, 0, LV_PART_MAIN);

    lv_obj_add_flag(hit_area, LV_OBJ_FLAG_CLICKABLE);

    if (callback != NULL) {
        lv_obj_add_event_cb(hit_area, callback, LV_EVENT_CLICKED, NULL);
    }

    return hit_area;
}

lv_obj_t *ui_components_create_header_bar(
    lv_obj_t *screen,
    const char *title)
{
    if (screen == NULL || title == NULL) {
        return NULL;
    }

    lv_obj_t *header = lv_obj_create(screen);
    lv_obj_remove_style_all(header);
    lv_obj_set_size(header, 368, 48);
    lv_obj_set_pos(header, 0, HEADER_TOP_OFFSET);
    lv_obj_set_style_bg_opa(header, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(header, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(header, 0, LV_PART_MAIN);
    lv_obj_clear_flag(header, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title_label = lv_label_create(header);
    lv_label_set_text(title_label, title);
    lv_obj_set_width(title_label, 228);
    lv_label_set_long_mode(title_label, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_color(
        title_label, lv_color_hex(0xFFFFFF), LV_PART_MAIN);
    lv_obj_set_style_text_font(
        title_label, &lv_font_montserrat_26, LV_PART_MAIN);
    lv_obj_align(title_label, LV_ALIGN_LEFT_MID, 16, 0);

    lv_obj_t *time_label = lv_label_create(header);
    lv_label_set_text(time_label, current_header_time);
    lv_obj_set_width(time_label, 140);
    lv_obj_set_style_text_align(
        time_label, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        time_label, lv_color_hex(0xA1A1AA), LV_PART_MAIN);
    lv_obj_align(time_label, LV_ALIGN_RIGHT_MID, -12, 0);

    if (header_time_label_count < MAX_HEADER_TIME_LABELS) {
        header_time_labels[header_time_label_count++] = time_label;
    }

    return header;
}

lv_obj_t *ui_components_create_header_bar_at(
    lv_obj_t *screen,
    const char *title,
    lv_coord_t y,
    lv_coord_t height)
{
    lv_obj_t *header = ui_components_create_header_bar(screen, title);

    if (header != NULL) {
        lv_obj_set_size(header, 368, height);
        lv_obj_set_pos(header, 0, y);
    }

    return header;
}

void ui_components_set_header_time(const char *time_text)
{
    snprintf(
        current_header_time, sizeof(current_header_time), "%s",
        time_text != NULL ? time_text : "--:--");

    for (size_t i = 0; i < header_time_label_count; i++) {
        if (header_time_labels[i] != NULL) {
            lv_label_set_text(header_time_labels[i], current_header_time);
        }
    }
}
