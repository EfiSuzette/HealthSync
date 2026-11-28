#include "ui_temperature.h"

#include <math.h>
#include <stdio.h>

#include "sensor_hub.h"
#include "ui_components.h"

static lv_obj_t *lbl_temperature = NULL;
static lv_obj_t *lbl_status = NULL;

static void temperature_screen_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);

    if (code == LV_EVENT_SCREEN_LOADED) {
        if (lbl_temperature != NULL) {
            lv_label_set_text(lbl_temperature, "--.-- °C");
            lv_obj_clear_flag(lbl_temperature, LV_OBJ_FLAG_HIDDEN);
        }

        if (lbl_status != NULL) {
            lv_label_set_text(lbl_status, "");
            lv_obj_add_flag(lbl_status, LV_OBJ_FLAG_HIDDEN);
        }

        sensor_hub_set_temperature_enabled(true);
    } else if (code == LV_EVENT_SCREEN_UNLOADED) {
        sensor_hub_set_temperature_enabled(false);
    }
}

lv_obj_t *ui_temperature_create(
    ui_event_cb_t gesture_back_callback)
{
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, lv_color_black(), LV_PART_MAIN);

    if (gesture_back_callback != NULL) {
        lv_obj_add_event_cb(
            screen, gesture_back_callback, LV_EVENT_GESTURE, NULL);
    }
    lv_obj_add_event_cb(
        screen, temperature_screen_event_cb, LV_EVENT_ALL, NULL);

    ui_components_create_header_bar(screen, "SKIN TEMPERATURE");

    lv_obj_t *card = lv_obj_create(screen);
    lv_obj_set_size(card, 344, 280);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 90);
    ui_components_apply_card_style(card);

    lv_obj_t *header = lv_label_create(card);
    lv_label_set_text(header, "SKIN TEMP");
    lv_obj_set_style_text_color(
        header, lv_color_hex(0xFF9500), LV_PART_MAIN);
    lv_obj_align(header, LV_ALIGN_TOP_MID, 0, 20);

    lbl_temperature = lv_label_create(card);
    lv_label_set_text(lbl_temperature, "--.-- °C");
    lv_obj_set_width(lbl_temperature, 320);
    lv_label_set_long_mode(lbl_temperature, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_color(
        lbl_temperature, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        lbl_temperature, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(
        lbl_temperature, &lv_font_montserrat_36, LV_PART_MAIN);
    lv_obj_align(lbl_temperature, LV_ALIGN_CENTER, 0, -10);

    lbl_status = lv_label_create(card);
    lv_label_set_text(lbl_status, "");
    lv_obj_set_style_text_color(
        lbl_status, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(lbl_status, LV_ALIGN_CENTER, 0, -10);
    lv_obj_add_flag(lbl_status, LV_OBJ_FLAG_HIDDEN);

    return screen;
}

void ui_temperature_update(float temp_c)
{
    if (lbl_temperature == NULL || lbl_status == NULL) {
        return;
    }

    if (isnan(temp_c)) {
        lv_label_set_text(lbl_status, "Reading failed");
        lv_obj_add_flag(lbl_temperature, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(lbl_status, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    char text[32];
    snprintf(text, sizeof(text), "%.2f °C", (double)temp_c);
    lv_label_set_text(lbl_temperature, text);
    lv_obj_clear_flag(lbl_temperature, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(lbl_status, LV_OBJ_FLAG_HIDDEN);
}
