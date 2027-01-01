#include "ui_home.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>

#include "lvgl.h"
#include "ui_components.h"
#include "ui_symbols.h"

#define HEADER_TOP_OFFSET 15

static lv_obj_t *lbl_steps = NULL;
static lv_obj_t *lbl_bluetooth = NULL;
static lv_obj_t *lbl_battery = NULL;
static lv_obj_t *lbl_charge = NULL;
static lv_obj_t *lbl_temperature = NULL;
static lv_obj_t *lbl_heart_rate = NULL;
static lv_obj_t *lbl_spo2 = NULL;
static lv_obj_t *lbl_time_hour = NULL;
static lv_obj_t *lbl_time_colon = NULL;
static lv_obj_t *lbl_time_minute = NULL;
static lv_obj_t *lbl_time_period = NULL;
static lv_obj_t *lbl_date = NULL;
static bool home_gesture_seen;
static ui_event_cb_t home_settings_callback;

static void home_gesture_guard_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_GESTURE) {
        home_gesture_seen = true;
    }
}

static void home_settings_button_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESSED) {
        home_gesture_seen = false;
    } else if (code == LV_EVENT_CLICKED && !home_gesture_seen &&
               home_settings_callback != NULL) {
        home_settings_callback(event);
    }
}

static lv_obj_t *create_metric_card(
    lv_obj_t *screen,
    lv_coord_t x,
    lv_coord_t y,
    const char *icon_text,
    const lv_font_t *icon_font,
    lv_color_t accent_color,
    const char *initial_value,
    const lv_font_t *value_font)
{
    lv_obj_t *card = lv_obj_create(screen);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 162, 92);
    lv_obj_set_pos(card, x, y);
    lv_obj_set_style_bg_color(
        card, lv_color_hex(0x111113), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 14, LV_PART_MAIN);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_GESTURE_BUBBLE);

    lv_obj_t *icon = lv_label_create(card);
    lv_label_set_text(icon, icon_text);
    lv_obj_set_style_text_font(
        icon, icon_font, LV_PART_MAIN);
    lv_obj_set_style_text_color(icon, accent_color, LV_PART_MAIN);
    lv_obj_align(icon, LV_ALIGN_TOP_LEFT, 0, -3);

    lv_obj_t *value = lv_label_create(card);
    lv_label_set_text(value, initial_value);
    lv_obj_set_width(value, 134);
    lv_obj_set_style_text_font(value, value_font, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        value, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        value, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_align(value, LV_ALIGN_BOTTOM_LEFT, 0, 2);

    return value;
}

lv_obj_t *ui_home_create(const ui_home_navigation_t *navigation)
{
    if (navigation == NULL) {
        return NULL;
    }

    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, LV_PART_MAIN);

    // Record swipes before navigation callbacks so a swipe cannot also click Settings.
    lv_obj_add_event_cb(
        screen, home_gesture_guard_cb, LV_EVENT_GESTURE, NULL);
    if (navigation->open_apps != NULL) {
        lv_obj_add_event_cb(
            screen, navigation->open_apps, LV_EVENT_GESTURE, NULL);
    }
    if (navigation->open_sos != NULL) {
        lv_obj_add_event_cb(
            screen, navigation->open_sos, LV_EVENT_GESTURE, NULL);
    }

    /* Keep the dashboard's Settings tap target while removing its visible pill. */
    lv_obj_t *top_bar = lv_btn_create(screen);
    lv_obj_remove_style_all(top_bar);
    lv_obj_set_size(top_bar, 344, 44);
    lv_obj_align(top_bar, LV_ALIGN_TOP_MID, 0, HEADER_TOP_OFFSET);
    lv_obj_set_ext_click_area(top_bar, 12);
    lv_obj_set_style_bg_opa(top_bar, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_add_flag(top_bar, LV_OBJ_FLAG_GESTURE_BUBBLE);

    if (navigation->open_settings != NULL) {
        home_settings_callback = navigation->open_settings;
        lv_obj_add_event_cb(
            top_bar, home_settings_button_cb, LV_EVENT_PRESSED, NULL);
        lv_obj_add_event_cb(
            top_bar, home_settings_button_cb, LV_EVENT_CLICKED, NULL);
    }

    lv_obj_t *status_group = lv_obj_create(top_bar);
    lv_obj_remove_style_all(status_group);
    lv_obj_set_size(status_group, 112, 36);
    lv_obj_align(status_group, LV_ALIGN_RIGHT_MID, -12, 0);
    lv_obj_set_flex_flow(status_group, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(
        status_group, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
        LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(status_group, 8, LV_PART_MAIN);
    lv_obj_clear_flag(status_group, LV_OBJ_FLAG_SCROLLABLE);

    lbl_bluetooth = lv_label_create(status_group);
    lv_label_set_text(lbl_bluetooth, LV_SYMBOL_BLUETOOTH);
    lv_obj_set_style_text_font(
        lbl_bluetooth, &lv_font_montserrat_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        lbl_bluetooth, lv_color_hex(0x888899), LV_PART_MAIN);
    lbl_battery = lv_label_create(status_group);
    lv_label_set_text(lbl_battery, LV_SYMBOL_BATTERY_FULL);
    lv_obj_set_style_text_font(
        lbl_battery, &lv_font_montserrat_26, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        lbl_battery, lv_color_white(), LV_PART_MAIN);
    lv_obj_add_flag(lbl_battery, LV_OBJ_FLAG_HIDDEN);

    lbl_charge = lv_label_create(status_group);
    lv_label_set_text(lbl_charge, LV_SYMBOL_CHARGE);
    lv_obj_set_style_text_font(
        lbl_charge, &lv_font_montserrat_20, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        lbl_charge, lv_color_white(), LV_PART_MAIN);
    lv_obj_add_flag(lbl_charge, LV_OBJ_FLAG_HIDDEN);

    lbl_date = lv_label_create(screen);
    lv_label_set_text(lbl_date, "NOV 16");
    lv_obj_set_width(lbl_date, 348);
    lv_obj_set_style_text_align(lbl_date, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(
        lbl_date, &lv_font_montserrat_28, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        lbl_date, lv_color_hex(0x8E8E93), LV_PART_MAIN);
    lv_obj_set_style_text_letter_space(lbl_date, 2, LV_PART_MAIN);
    lv_obj_align(lbl_date, LV_ALIGN_TOP_MID, 0, 82);

    lv_obj_t *clock_row = lv_obj_create(screen);
    lv_obj_remove_style_all(clock_row);
    lv_obj_set_size(clock_row, 270, 62);
    lv_obj_align(clock_row, LV_ALIGN_TOP_MID, 0, 122);
    lv_obj_clear_flag(clock_row, LV_OBJ_FLAG_SCROLLABLE);

    lbl_time_hour = lv_label_create(clock_row);
    lv_label_set_text(lbl_time_hour, "18");
    lv_obj_set_width(lbl_time_hour, 90);
    lv_obj_set_style_text_font(
        lbl_time_hour, &lv_font_montserrat_48, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        lbl_time_hour, lv_color_hex(0xA1A1AA), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        lbl_time_hour, LV_TEXT_ALIGN_RIGHT, LV_PART_MAIN);
    lv_obj_align(lbl_time_hour, LV_ALIGN_LEFT_MID, 13, 0);

    lbl_time_colon = lv_label_create(clock_row);
    lv_label_set_text(lbl_time_colon, ":");
    lv_obj_set_width(lbl_time_colon, 24);
    lv_obj_set_style_text_font(
        lbl_time_colon, &lv_font_montserrat_48, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        lbl_time_colon, lv_color_hex(0x52525B), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        lbl_time_colon, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(lbl_time_colon, LV_ALIGN_LEFT_MID, 103, 0);

    lbl_time_minute = lv_label_create(clock_row);
    lv_label_set_text(lbl_time_minute, "44");
    lv_obj_set_width(lbl_time_minute, 90);
    lv_obj_set_style_text_font(
        lbl_time_minute, &lv_font_montserrat_48, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        lbl_time_minute, lv_color_hex(0xA1A1AA), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        lbl_time_minute, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_align(lbl_time_minute, LV_ALIGN_LEFT_MID, 127, 0);

    lbl_time_period = lv_label_create(clock_row);
    lv_label_set_text(lbl_time_period, "");
    lv_obj_set_width(lbl_time_period, 48);
    lv_obj_set_style_text_font(
        lbl_time_period, &lv_font_montserrat_28, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        lbl_time_period, lv_color_hex(0xA1A1AA), LV_PART_MAIN);
    lv_obj_align(lbl_time_period, LV_ALIGN_LEFT_MID, 207, 11);

    lbl_heart_rate = create_metric_card(
        screen, 16, 236,
        UI_SYMBOL_HEART, &lv_fontawesome_watch_26,
        lv_color_hex(0xFF3B30), "-",
        &lv_font_montserrat_36);
    lbl_spo2 = create_metric_card(
        screen, 190, 236,
        UI_SYMBOL_DROPLET, &lv_fontawesome_watch_26,
        lv_color_hex(0x0A84FF), "-",
        &lv_font_montserrat_36);
    lbl_steps = create_metric_card(
        screen, 16, 340,
        UI_SYMBOL_SHOE_PRINTS, &lv_fontawesome_watch_26,
        lv_color_hex(0x30D158), "0",
        &lv_font_montserrat_34);
    lbl_temperature = create_metric_card(
        screen, 190, 340,
        UI_SYMBOL_TEMP_EMPTY, &lv_fontawesome_watch_26,
        lv_color_hex(0xFF9F0A), "-°C",
        &lv_font_montserrat_34);

    return screen;
}

void ui_home_set_steps(uint32_t step_count)
{
    if (lbl_steps != NULL) {
        lv_label_set_text_fmt(
            lbl_steps, "%lu", (unsigned long)step_count);
    }
}

void ui_home_set_vitals(
    float temp_c,
    bool temp_valid,
    uint16_t heart_rate_bpm,
    bool heart_rate_valid,
    uint8_t spo2_percent,
    bool spo2_valid)
{
    if (lbl_temperature != NULL) {
        if (temp_valid) {
            char temperature_text[16];
            snprintf(
                temperature_text, sizeof(temperature_text),
                "%.1f°C", (double)temp_c);
            lv_label_set_text(lbl_temperature, temperature_text);
        } else {
            lv_label_set_text(lbl_temperature, "-°C");
        }
    }

    if (lbl_heart_rate != NULL) {
        if (heart_rate_valid) {
            lv_label_set_text_fmt(
                lbl_heart_rate, "%u", (unsigned)heart_rate_bpm);
        } else {
            lv_label_set_text(lbl_heart_rate, "-");
        }
    }

    if (lbl_spo2 != NULL) {
        if (spo2_valid) {
            lv_label_set_text_fmt(
                lbl_spo2, "%u%%", (unsigned)spo2_percent);
        } else {
            lv_label_set_text(lbl_spo2, "-");
        }
    }
}

void ui_home_set_temperature(float temp_c, bool temp_valid)
{
    if (lbl_temperature == NULL) {
        return;
    }

    if (temp_valid) {
        char temperature_text[16];
        snprintf(
            temperature_text, sizeof(temperature_text),
            "%.1f°C", (double)temp_c);
        lv_label_set_text(lbl_temperature, temperature_text);
    } else {
        lv_label_set_text(lbl_temperature, "-°C");
    }
}

void ui_home_set_datetime(const char *time_text, const char *date_text)
{
    if (lbl_date != NULL) {
        lv_label_set_text(
            lbl_date, date_text != NULL ? date_text : "Date not set");
    }

    if (lbl_time_hour == NULL || lbl_time_colon == NULL ||
        lbl_time_minute == NULL || lbl_time_period == NULL) {
        return;
    }

    const char *time_value = time_text != NULL ? time_text : "--:--";
    const char *separator = strchr(time_value, ':');
    if (separator == NULL) {
        lv_label_set_text(lbl_time_hour, time_value);
        lv_label_set_text(lbl_time_colon, "");
        lv_label_set_text(lbl_time_minute, "");
        lv_label_set_text(lbl_time_period, "");
        return;
    }

    char hour[12];
    size_t hour_length = (size_t)(separator - time_value);
    if (hour_length >= sizeof(hour)) {
        hour_length = sizeof(hour) - 1;
    }
    memcpy(hour, time_value, hour_length);
    hour[hour_length] = '\0';

    lv_label_set_text(lbl_time_hour, hour);
    lv_label_set_text(lbl_time_colon, ":");
    const char *period = strchr(separator + 1, ' ');
    char minute[3];
    size_t minute_length = period != NULL
        ? (size_t)(period - (separator + 1))
        : strlen(separator + 1);
    if (minute_length > sizeof(minute) - 1) {
        minute_length = sizeof(minute) - 1;
    }
    memcpy(minute, separator + 1, minute_length);
    minute[minute_length] = '\0';
    lv_label_set_text(lbl_time_minute, minute);
    lv_label_set_text(lbl_time_period, period != NULL ? period + 1 : "");

    if (period != NULL) {
        lv_obj_align(lbl_time_hour, LV_ALIGN_LEFT_MID, 13, 0);
        lv_obj_align(lbl_time_colon, LV_ALIGN_LEFT_MID, 103, 0);
        lv_obj_align(lbl_time_minute, LV_ALIGN_LEFT_MID, 127, 0);
        lv_obj_align(lbl_time_period, LV_ALIGN_LEFT_MID, 207, 11);
    } else {
        lv_obj_align(lbl_time_hour, LV_ALIGN_LEFT_MID, 33, 0);
        lv_obj_align(lbl_time_colon, LV_ALIGN_LEFT_MID, 123, 0);
        lv_obj_align(lbl_time_minute, LV_ALIGN_LEFT_MID, 147, 0);
        lv_obj_align(lbl_time_period, LV_ALIGN_LEFT_MID, 237, 11);
    }
}

void ui_home_set_ble_state(ble_ui_state_t state)
{
    if (lbl_bluetooth == NULL) {
        return;
    }

    lv_color_t color;
    switch (state) {
        case BLE_UI_STATE_STOPPED:
            color = lv_color_hex(0x4A4A4E);
            break;
        case BLE_UI_STATE_ADVERTISING:
            color = lv_color_hex(0xFF9F0A);
            break;
        case BLE_UI_STATE_CONNECTED:
            color = lv_color_hex(0x00D2FF);
            break;
        default:
            color = lv_color_hex(0x4A4A4E);
            break;
    }

    lv_obj_set_style_text_color(lbl_bluetooth, color, LV_PART_MAIN);
}

void ui_home_set_battery_state(
    bool battery_present,
    bool usb_present,
    bool charging,
    uint8_t battery_percent)
{
    if (lbl_battery == NULL || lbl_charge == NULL) {
        return;
    }

    if (!battery_present) {
        if (usb_present) {
            lv_label_set_text(lbl_battery, LV_SYMBOL_USB);
            lv_obj_clear_flag(lbl_battery, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(lbl_battery, LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_add_flag(lbl_charge, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    const char *battery_symbol = LV_SYMBOL_BATTERY_EMPTY;
    if (battery_percent >= 88) {
        battery_symbol = LV_SYMBOL_BATTERY_FULL;
    } else if (battery_percent >= 63) {
        battery_symbol = LV_SYMBOL_BATTERY_3;
    } else if (battery_percent >= 38) {
        battery_symbol = LV_SYMBOL_BATTERY_2;
    } else if (battery_percent >= 13) {
        battery_symbol = LV_SYMBOL_BATTERY_1;
    }

    lv_label_set_text(lbl_battery, battery_symbol);
    lv_obj_clear_flag(lbl_battery, LV_OBJ_FLAG_HIDDEN);
    if (charging) {
        lv_obj_clear_flag(lbl_charge, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(lbl_charge, LV_OBJ_FLAG_HIDDEN);
    }
}

void ui_home_set_sos_available(bool available)
{
    (void)available;
}
