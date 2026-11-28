#include "ui_motion.h"

#include <stdio.h>

#include "ui_components.h"

static lv_obj_t *lbl_accel_x = NULL;
static lv_obj_t *lbl_accel_y = NULL;
static lv_obj_t *lbl_accel_z = NULL;
static lv_obj_t *lbl_gyro_x = NULL;
static lv_obj_t *lbl_gyro_y = NULL;
static lv_obj_t *lbl_gyro_z = NULL;

static void format_value(
    char *buffer,
    size_t buffer_size,
    const char *axis,
    float value,
    unsigned decimals,
    const char *unit)
{
    char sign = (value < 0.0f) ? '-' : '+';
    float abs_value = (value < 0.0f) ? -value : value;
    int whole = (int)abs_value;

    if (decimals == 3) {
        int fraction =
            (int)((abs_value - whole) * 1000.0f + 0.5f);
        if (fraction >= 1000) {
            whole++;
            fraction -= 1000;
        }
        snprintf(
            buffer, buffer_size, "%s %c%d.%03d %s",
            axis, sign, whole, fraction, unit);
    } else {
        int fraction =
            (int)((abs_value - whole) * 100.0f + 0.5f);
        if (fraction >= 100) {
            whole++;
            fraction -= 100;
        }
        snprintf(
            buffer, buffer_size, "%s %c%d.%02d %s",
            axis, sign, whole, fraction, unit);
    }
}

lv_obj_t *ui_motion_create(
    ui_event_cb_t back_callback,
    ui_event_cb_t gesture_back_callback)
{
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, lv_color_black(), LV_PART_MAIN);

    if (gesture_back_callback != NULL) {
        lv_obj_add_event_cb(
            screen, gesture_back_callback, LV_EVENT_GESTURE, NULL);
    }

    ui_components_create_header_bar(
        screen, "MOTION IMU", back_callback);

    lv_obj_t *accel_card = lv_obj_create(screen);
    lv_obj_set_size(accel_card, 344, 170);
    lv_obj_align(accel_card, LV_ALIGN_TOP_MID, 0, 68);
    ui_components_apply_card_style(accel_card);

    lv_obj_t *accel_header = lv_label_create(accel_card);
    lv_label_set_text(accel_header, "ACCELEROMETER (g)");
    lv_obj_set_style_text_color(
        accel_header, lv_color_hex(0x30D158), LV_PART_MAIN);
    lv_obj_align(accel_header, LV_ALIGN_TOP_LEFT, 6, 2);

    lbl_accel_x = lv_label_create(accel_card);
    lv_obj_set_width(lbl_accel_x, 280);
    lv_label_set_text(lbl_accel_x, "X: +0.000 g");
    lv_obj_set_style_text_color(
        lbl_accel_x, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(lbl_accel_x, LV_ALIGN_TOP_LEFT, 6, 36);

    lbl_accel_y = lv_label_create(accel_card);
    lv_obj_set_width(lbl_accel_y, 280);
    lv_label_set_text(lbl_accel_y, "Y: +0.000 g");
    lv_obj_set_style_text_color(
        lbl_accel_y, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(lbl_accel_y, LV_ALIGN_TOP_LEFT, 6, 72);

    lbl_accel_z = lv_label_create(accel_card);
    lv_obj_set_width(lbl_accel_z, 280);
    lv_label_set_text(lbl_accel_z, "Z: +0.000 g");
    lv_obj_set_style_text_color(
        lbl_accel_z, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(lbl_accel_z, LV_ALIGN_TOP_LEFT, 6, 108);

    lv_obj_t *gyro_card = lv_obj_create(screen);
    lv_obj_set_size(gyro_card, 344, 180);
    lv_obj_align(gyro_card, LV_ALIGN_TOP_MID, 0, 248);
    ui_components_apply_card_style(gyro_card);

    lv_obj_t *gyro_header = lv_label_create(gyro_card);
    lv_label_set_text(gyro_header, "GYROSCOPE (dps)");
    lv_obj_set_style_text_color(
        gyro_header, lv_color_hex(0x00E5FF), LV_PART_MAIN);
    lv_obj_align(gyro_header, LV_ALIGN_TOP_LEFT, 6, 2);

    lbl_gyro_x = lv_label_create(gyro_card);
    lv_obj_set_width(lbl_gyro_x, 280);
    lv_label_set_text(lbl_gyro_x, "X: +0.00 dps");
    lv_obj_set_style_text_color(
        lbl_gyro_x, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(lbl_gyro_x, LV_ALIGN_TOP_LEFT, 6, 36);

    lbl_gyro_y = lv_label_create(gyro_card);
    lv_obj_set_width(lbl_gyro_y, 280);
    lv_label_set_text(lbl_gyro_y, "Y: +0.00 dps");
    lv_obj_set_style_text_color(
        lbl_gyro_y, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(lbl_gyro_y, LV_ALIGN_TOP_LEFT, 6, 72);

    lbl_gyro_z = lv_label_create(gyro_card);
    lv_obj_set_width(lbl_gyro_z, 280);
    lv_label_set_text(lbl_gyro_z, "Z: +0.00 dps");
    lv_obj_set_style_text_color(
        lbl_gyro_z, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(lbl_gyro_z, LV_ALIGN_TOP_LEFT, 6, 108);

    return screen;
}

void ui_motion_update(const sensor_readings_t *readings)
{
    if (readings == NULL) {
        return;
    }

    char text[32];

    if (lbl_accel_x != NULL) {
        format_value(text, sizeof(text), "X:", readings->accel_x, 3, "g");
        lv_label_set_text(lbl_accel_x, text);

        format_value(text, sizeof(text), "Y:", readings->accel_y, 3, "g");
        lv_label_set_text(lbl_accel_y, text);

        format_value(text, sizeof(text), "Z:", readings->accel_z, 3, "g");
        lv_label_set_text(lbl_accel_z, text);
    }

    if (lbl_gyro_x != NULL) {
        format_value(text, sizeof(text), "X:", readings->gyro_x, 2, "dps");
        lv_label_set_text(lbl_gyro_x, text);

        format_value(text, sizeof(text), "Y:", readings->gyro_y, 2, "dps");
        lv_label_set_text(lbl_gyro_y, text);

        format_value(text, sizeof(text), "Z:", readings->gyro_z, 2, "dps");
        lv_label_set_text(lbl_gyro_z, text);
    }
}