#include "ui_voice.h"

#include "ui_components.h"

lv_obj_t *ui_voice_create(ui_event_cb_t gesture_back_callback)
{
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, lv_color_black(), LV_PART_MAIN);

    if (gesture_back_callback != NULL) {
        lv_obj_add_event_cb(
            screen, gesture_back_callback, LV_EVENT_GESTURE, NULL);
    }

    ui_components_create_header_bar(screen, "VOICE SYMPTOMS");

    lv_obj_t *label = lv_label_create(screen);
    lv_label_set_text(label, "Under Development");
    lv_obj_set_style_text_color(label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(
        label, &lv_font_montserrat_28, LV_PART_MAIN);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, 24);

    return screen;
}
