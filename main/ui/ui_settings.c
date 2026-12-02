#include "ui_settings.h"

#include <stddef.h>
#include <stdio.h>

#include "lvgl.h"
#include "ui_components.h"

#define SETTINGS_ROW_WIDTH 344
#define SETTINGS_ROW_HEIGHT 76
#define BRIGHTNESS_STEP_PERCENT 5
#define BRIGHTNESS_MIN_PERCENT 5
#define BRIGHTNESS_MAX_PERCENT 100
#define DISPLAY_TIMEOUT_OPTION_COUNT 4
#define SETTINGS_SECTION_CONTROL_OFFSET 34
#define SETTINGS_CONTROL_LABEL_INSET 20
#define BRIGHTNESS_TITLE_Y 24
#define TIMEOUT_TITLE_Y 148
#define BRIGHTNESS_CONTROLS_Y \
    (BRIGHTNESS_TITLE_Y + SETTINGS_SECTION_CONTROL_OFFSET)
#define TIMEOUT_CONTROLS_Y \
    (TIMEOUT_TITLE_Y + SETTINGS_SECTION_CONTROL_OFFSET)

static lv_obj_t *lbl_ble_state;
static lv_obj_t *lbl_ble_icon;
static lv_obj_t *lbl_ble_description;
static lv_obj_t *btn_ble_toggle;
static lv_obj_t *lbl_ble_toggle;
static lv_obj_t *lbl_brightness;
static lv_obj_t *lbl_display_timeout;
static lv_obj_t *lbl_current_time;
static lv_obj_t *lbl_current_date;
static lv_obj_t *btn_time_format_12h;
static lv_obj_t *btn_time_format_24h;
static lv_obj_t *btn_brightness_decrease;
static lv_obj_t *btn_brightness_increase;
static lv_obj_t *btn_timeout_decrease;
static lv_obj_t *btn_timeout_increase;
static ui_brightness_changed_cb_t brightness_changed_callback;
static ui_display_timeout_changed_cb_t timeout_changed_callback;
static ui_event_cb_t settings_row_callbacks[4];
static ui_event_cb_t ble_toggle_callback_storage;
static ui_event_cb_t brightness_adjust_callback_storage;
static ui_event_cb_t timeout_adjust_callback_storage;
static ui_event_cb_t time_format_event_callback_storage;
static ui_time_format_changed_cb_t time_format_changed_callback;
static uint8_t current_brightness_percent = 80;
static uint32_t current_timeout_seconds = 15;
static bool current_time_format_24h = true;
static bool settings_gesture_seen;

static const uint32_t display_timeout_options[DISPLAY_TIMEOUT_OPTION_COUNT] = {
    15, 30, 60, 0
};

static void settings_gesture_guard_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_GESTURE) {
        settings_gesture_seen = true;
    }
}

static void settings_guarded_button_event_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESSED) {
        settings_gesture_seen = false;
        return;
    }

    if (code == LV_EVENT_CLICKED && !settings_gesture_seen) {
        ui_event_cb_t *callback = lv_event_get_user_data(event);
        if (callback != NULL && *callback != NULL) {
            (*callback)(event);
        }
    }
}

static lv_obj_t *create_detail_screen(
    const char *title,
    ui_event_cb_t gesture_back_callback)
{
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, lv_color_black(), LV_PART_MAIN);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    if (gesture_back_callback != NULL) {
        lv_obj_add_event_cb(
            screen, settings_gesture_guard_cb, LV_EVENT_GESTURE, NULL);
        lv_obj_add_event_cb(
            screen, gesture_back_callback, LV_EVENT_GESTURE, NULL);
    }

    ui_components_create_header_bar(screen, title);
    return screen;
}

static lv_obj_t *create_settings_row(
    lv_obj_t *screen,
    const char *title,
    lv_coord_t y,
    ui_event_cb_t callback,
    size_t callback_index)
{
    lv_obj_t *row = lv_btn_create(screen);
    lv_obj_set_size(row, SETTINGS_ROW_WIDTH, SETTINGS_ROW_HEIGHT);
    lv_obj_align(row, LV_ALIGN_TOP_MID, 0, y);
    lv_obj_set_style_bg_color(
        row, lv_color_hex(0x12141A), LV_PART_MAIN);
    lv_obj_set_style_radius(row, 14, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(row, 0, LV_PART_MAIN);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_GESTURE_BUBBLE);

    settings_row_callbacks[callback_index] = callback;
    lv_obj_add_event_cb(
        row, settings_guarded_button_event_cb, LV_EVENT_PRESSED,
        &settings_row_callbacks[callback_index]);
    lv_obj_add_event_cb(
        row, settings_guarded_button_event_cb, LV_EVENT_CLICKED,
        &settings_row_callbacks[callback_index]);

    lv_obj_t *name = lv_label_create(row);
    lv_label_set_text(name, title);
    lv_obj_set_style_text_color(name, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(name, LV_ALIGN_LEFT_MID, 15, 0);
    return row;
}

lv_obj_t *ui_settings_create(
    ui_event_cb_t gesture_back_callback,
    ui_event_cb_t open_bluetooth_callback,
    ui_event_cb_t open_display_callback,
    ui_event_cb_t open_datetime_callback,
    ui_event_cb_t open_device_info_callback)
{
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, lv_color_black(), LV_PART_MAIN);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    if (gesture_back_callback != NULL) {
        lv_obj_add_event_cb(
            screen, settings_gesture_guard_cb, LV_EVENT_GESTURE, NULL);
        lv_obj_add_event_cb(
            screen, gesture_back_callback, LV_EVENT_GESTURE, NULL);
    }

    ui_components_create_header_bar_at(screen, "SETTINGS", 0, 56);
    create_settings_row(
        screen, "Bluetooth", 68, open_bluetooth_callback, 0);
    create_settings_row(
        screen, "Display", 156, open_display_callback, 1);
    create_settings_row(
        screen, "Date & Time", 244, open_datetime_callback, 2);
    create_settings_row(
        screen, "Device Info", 332, open_device_info_callback, 3);

    return screen;
}

lv_obj_t *ui_settings_create_bluetooth(
    ui_event_cb_t gesture_back_callback,
    ui_event_cb_t ble_toggle_callback)
{
    lv_obj_t *screen = create_detail_screen("BLUETOOTH", gesture_back_callback);
    lv_obj_t *card = lv_obj_create(screen);
    lv_obj_set_size(card, 348, 360);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 68);
    ui_components_apply_card_style(card);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lbl_ble_icon = lv_label_create(card);
    lv_label_set_text(lbl_ble_icon, LV_SYMBOL_BLUETOOTH);
    lv_obj_set_style_text_font(
        lbl_ble_icon, &lv_font_montserrat_28, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        lbl_ble_icon, lv_color_hex(0x00E5FF), LV_PART_MAIN);
    lv_obj_align(lbl_ble_icon, LV_ALIGN_TOP_MID, 0, 28);

    lbl_ble_state = lv_label_create(card);
    lv_obj_set_width(lbl_ble_state, 348);
    lv_label_set_long_mode(lbl_ble_state, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_ble_state, "Sharing is off");
    lv_obj_set_style_text_color(
        lbl_ble_state, lv_color_hex(0xA1A1AA), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        lbl_ble_state, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(
        lbl_ble_state, &lv_font_montserrat_28, LV_PART_MAIN);
    lv_obj_align(lbl_ble_state, LV_ALIGN_TOP_MID, 0, 68);

    lbl_ble_description = lv_label_create(card);
    lv_obj_set_width(lbl_ble_description, 348);
    lv_label_set_long_mode(lbl_ble_description, LV_LABEL_LONG_WRAP);
    lv_label_set_text(
        lbl_ble_description,
        "Turn on sharing to let a nearby device read watch data.");
    lv_obj_set_style_text_color(
        lbl_ble_description, lv_color_hex(0xA1A1AA), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        lbl_ble_description, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(lbl_ble_description, LV_ALIGN_TOP_MID, 0, 108);

    btn_ble_toggle = lv_btn_create(card);
    lv_obj_set_size(btn_ble_toggle, 280, 70);
    lv_obj_align(btn_ble_toggle, LV_ALIGN_TOP_MID, 0, 228);
    lv_obj_set_style_bg_color(
        btn_ble_toggle, lv_color_hex(0x0066CC), LV_PART_MAIN);
    lv_obj_set_style_radius(btn_ble_toggle, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn_ble_toggle, 0, LV_PART_MAIN);
    lv_obj_set_style_outline_width(
        btn_ble_toggle, 0, LV_PART_MAIN | LV_STATE_ANY);
    lv_obj_set_style_pad_all(btn_ble_toggle, 0, LV_PART_MAIN);
    lv_obj_clear_flag(btn_ble_toggle, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(btn_ble_toggle, LV_OBJ_FLAG_GESTURE_BUBBLE);

    ble_toggle_callback_storage = ble_toggle_callback;
    lv_obj_add_event_cb(
        btn_ble_toggle, settings_guarded_button_event_cb,
        LV_EVENT_PRESSED, &ble_toggle_callback_storage);
    lv_obj_add_event_cb(
        btn_ble_toggle, settings_guarded_button_event_cb,
        LV_EVENT_CLICKED, &ble_toggle_callback_storage);

    lbl_ble_toggle = lv_label_create(btn_ble_toggle);
    lv_obj_set_width(lbl_ble_toggle, 260);
    lv_label_set_text(lbl_ble_toggle, "Start sharing");
    lv_obj_set_style_text_font(
        lbl_ble_toggle, &lv_font_montserrat_28, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        lbl_ble_toggle, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        lbl_ble_toggle, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_center(lbl_ble_toggle);

    ui_settings_set_ble_state(BLE_UI_STATE_STOPPED);
    return screen;
}

static void brightness_adjust_cb(lv_event_t *event)
{
    int direction = lv_event_get_target(event) == btn_brightness_increase
        ? 1
        : -1;
    int next_percent = (int)current_brightness_percent +
        direction * BRIGHTNESS_STEP_PERCENT;
    if (next_percent < BRIGHTNESS_MIN_PERCENT) {
        next_percent = BRIGHTNESS_MIN_PERCENT;
    } else if (next_percent > BRIGHTNESS_MAX_PERCENT) {
        next_percent = BRIGHTNESS_MAX_PERCENT;
    }

    if ((uint8_t)next_percent == current_brightness_percent) {
        return;
    }

    current_brightness_percent = (uint8_t)next_percent;
    if (brightness_changed_callback != NULL) {
        brightness_changed_callback(current_brightness_percent, true);
    }
}

static lv_obj_t *create_brightness_step_button(
    lv_obj_t *parent,
    const char *text,
    lv_coord_t x_offset,
    lv_coord_t y_offset,
    ui_event_cb_t *callback_storage)
{
    lv_obj_t *button = lv_btn_create(parent);
    // Keep adjustment controls at the same 70 px height as the other action buttons.
    lv_obj_set_size(button, 96, 70);
    lv_obj_align(button, LV_ALIGN_TOP_MID, x_offset, y_offset);
    lv_obj_set_style_bg_color(
        button, lv_color_hex(0x30343A), LV_PART_MAIN);
    lv_obj_set_style_radius(button, 12, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(button, 0, LV_PART_MAIN);
    lv_obj_add_flag(button, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(
        button, settings_guarded_button_event_cb, LV_EVENT_PRESSED,
        callback_storage);
    lv_obj_add_event_cb(
        button, settings_guarded_button_event_cb, LV_EVENT_CLICKED,
        callback_storage);

    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_color(label, lv_color_white(), LV_PART_MAIN);
    lv_obj_center(label);
    return button;
}

static void timeout_adjust_cb(lv_event_t *event)
{
    int direction = lv_event_get_target(event) == btn_timeout_increase ? 1 : -1;
    size_t index = 0;
    for (size_t i = 0; i < DISPLAY_TIMEOUT_OPTION_COUNT; i++) {
        if (display_timeout_options[i] == current_timeout_seconds) {
            index = i;
            break;
        }
    }

    // Wrap at either end so every timeout option remains reachable.
    index = direction > 0
        ? (index + 1) % DISPLAY_TIMEOUT_OPTION_COUNT
        : (index + DISPLAY_TIMEOUT_OPTION_COUNT - 1) %
            DISPLAY_TIMEOUT_OPTION_COUNT;
    current_timeout_seconds = display_timeout_options[index];
    ui_settings_set_display_timeout(current_timeout_seconds);

    if (timeout_changed_callback != NULL) {
        timeout_changed_callback(current_timeout_seconds);
    }
}

static void time_format_select_cb(lv_event_t *event)
{
    bool use_24_hour = lv_event_get_target(event) == btn_time_format_24h;
    if (use_24_hour == current_time_format_24h) {
        return;
    }

    ui_settings_set_time_format(use_24_hour);
    if (time_format_changed_callback != NULL) {
        time_format_changed_callback(use_24_hour);
    }
}

lv_obj_t *ui_settings_create_display(
    ui_event_cb_t gesture_back_callback,
    ui_brightness_changed_cb_t brightness_callback,
    uint8_t initial_brightness,
    ui_display_timeout_changed_cb_t timeout_callback,
    uint32_t initial_timeout_seconds)
{
    brightness_changed_callback = brightness_callback;
    timeout_changed_callback = timeout_callback;
    brightness_adjust_callback_storage = brightness_adjust_cb;
    timeout_adjust_callback_storage = timeout_adjust_cb;
    current_brightness_percent = initial_brightness;
    current_timeout_seconds = initial_timeout_seconds;
    lv_obj_t *screen = create_detail_screen("DISPLAY", gesture_back_callback);
    lv_obj_t *card = lv_obj_create(screen);
    lv_obj_set_size(card, 344, 360);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 68);
    ui_components_apply_card_style(card);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(card);
    lv_label_set_text(title, "Brightness");
    lv_obj_set_style_text_color(title, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 8, BRIGHTNESS_TITLE_Y);

    btn_brightness_decrease = create_brightness_step_button(
        card, "-", -104, BRIGHTNESS_CONTROLS_Y,
        &brightness_adjust_callback_storage);
    btn_brightness_increase = create_brightness_step_button(
        card, "+", 104, BRIGHTNESS_CONTROLS_Y,
        &brightness_adjust_callback_storage);

    lbl_brightness = lv_label_create(card);
    lv_obj_set_width(lbl_brightness, 348);
    lv_obj_set_style_text_color(
        lbl_brightness, lv_color_hex(0x00E5FF), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        lbl_brightness, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(
        lbl_brightness, LV_ALIGN_TOP_MID, 0,
        BRIGHTNESS_CONTROLS_Y + SETTINGS_CONTROL_LABEL_INSET);

    lv_obj_t *timeout_title = lv_label_create(card);
    lv_label_set_text(timeout_title, "Screen timeout");
    lv_obj_set_style_text_color(
        timeout_title, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(timeout_title, LV_ALIGN_TOP_LEFT, 8, TIMEOUT_TITLE_Y);

    btn_timeout_decrease = create_brightness_step_button(
        card, "<", -104, TIMEOUT_CONTROLS_Y,
        &timeout_adjust_callback_storage);
    btn_timeout_increase = create_brightness_step_button(
        card, ">", 104, TIMEOUT_CONTROLS_Y,
        &timeout_adjust_callback_storage);

    lbl_display_timeout = lv_label_create(card);
    lv_obj_set_width(lbl_display_timeout, 348);
    lv_obj_set_style_text_color(
        lbl_display_timeout, lv_color_hex(0x00E5FF), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        lbl_display_timeout, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(
        lbl_display_timeout, LV_ALIGN_TOP_MID, 0,
        TIMEOUT_CONTROLS_Y + SETTINGS_CONTROL_LABEL_INSET);

    ui_settings_set_brightness(initial_brightness);
    ui_settings_set_display_timeout(initial_timeout_seconds);
    return screen;
}

lv_obj_t *ui_settings_create_datetime(
    ui_event_cb_t gesture_back_callback,
    bool initial_24_hour,
    ui_time_format_changed_cb_t time_format_callback)
{
    current_time_format_24h = initial_24_hour;
    time_format_changed_callback = time_format_callback;
    lv_obj_t *screen = create_detail_screen("DATE & TIME", gesture_back_callback);
    lv_obj_t *card = lv_obj_create(screen);
    lv_obj_set_size(card, 344, 360);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 68);
    ui_components_apply_card_style(card);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *time_title = lv_label_create(card);
    lv_label_set_text(time_title, "Current Date & Time");
    lv_obj_set_width(time_title, 348);
    lv_obj_set_style_text_align(time_title, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        time_title, lv_color_hex(0xA1A1AA), LV_PART_MAIN);
    lv_obj_align(time_title, LV_ALIGN_TOP_MID, 0, 28);

    lbl_current_date = lv_label_create(card);
    lv_obj_set_width(lbl_current_date, 348);
    lv_obj_set_style_text_align(
        lbl_current_date, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        lbl_current_date, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(lbl_current_date, LV_ALIGN_TOP_MID, 0, 78);

    lbl_current_time = lv_label_create(card);
    lv_obj_set_width(lbl_current_time, 348);
    lv_obj_set_style_text_align(lbl_current_time, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        lbl_current_time, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(
        lbl_current_time, &lv_font_montserrat_28, LV_PART_MAIN);
    lv_obj_align(lbl_current_time, LV_ALIGN_TOP_MID, 0, 128);

    lv_obj_t *format_title = lv_label_create(card);
    lv_label_set_text(format_title, "Time format");
    lv_obj_set_style_text_color(
        format_title, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(format_title, LV_ALIGN_TOP_LEFT, 8, 192);

    time_format_event_callback_storage = time_format_select_cb;
    btn_time_format_12h = create_brightness_step_button(
        card, "12-hour", -76, 244, &time_format_event_callback_storage);
    btn_time_format_24h = create_brightness_step_button(
        card, "24-hour", 76, 244, &time_format_event_callback_storage);
    lv_obj_set_size(btn_time_format_12h, 142, 70);
    lv_obj_set_size(btn_time_format_24h, 142, 70);

    ui_settings_set_datetime("--:--", "Date not set");
    ui_settings_set_time_format(initial_24_hour);
    return screen;
}

lv_obj_t *ui_settings_create_device_info(
    ui_event_cb_t gesture_back_callback,
    const char *version)
{
    lv_obj_t *screen = create_detail_screen("DEVICE INFO", gesture_back_callback);
    lv_obj_t *card = lv_obj_create(screen);
    lv_obj_set_size(card, 344, 360);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 68);
    ui_components_apply_card_style(card);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *name = lv_label_create(card);
    lv_label_set_text(name, "HealthSync Watch");
    lv_obj_set_width(name, 348);
    lv_label_set_long_mode(name, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(name, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_align(name, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(name, LV_ALIGN_TOP_MID, 0, 30);

    lv_obj_t *version_label = lv_label_create(card);
    lv_label_set_text_fmt(version_label, "Version %s", version ? version : "unknown");
    lv_obj_set_width(version_label, 348);
    lv_label_set_long_mode(version_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(
        version_label, lv_color_hex(0xA1A1AA), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        version_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(version_label, LV_ALIGN_TOP_MID, 0, 80);

    return screen;
}

void ui_settings_set_ble_state(ble_ui_state_t state)
{
    if (lbl_ble_state != NULL && lbl_ble_toggle != NULL &&
        btn_ble_toggle != NULL) {
        switch (state) {
            case BLE_UI_STATE_STOPPED:
                lv_label_set_text(lbl_ble_state, "Sharing is off");
                lv_obj_set_style_text_color(
                    lbl_ble_state, lv_color_hex(0xA1A1AA), LV_PART_MAIN);
                lv_obj_set_style_text_color(
                    lbl_ble_icon, lv_color_hex(0xA1A1AA), LV_PART_MAIN);
                lv_label_set_text(
                    lbl_ble_description,
                    "Turn on sharing to let a nearby device read watch data.");
                lv_label_set_text(lbl_ble_toggle, "Start sharing");
                lv_obj_set_style_bg_color(
                    btn_ble_toggle, lv_color_hex(0x0066CC), LV_PART_MAIN);
                break;
            case BLE_UI_STATE_ADVERTISING:
                lv_label_set_text(lbl_ble_state, "Waiting for connection");
                lv_obj_set_style_text_color(
                    lbl_ble_state, lv_color_hex(0xFF9500), LV_PART_MAIN);
                lv_obj_set_style_text_color(
                    lbl_ble_icon, lv_color_hex(0xFF9500), LV_PART_MAIN);
                lv_label_set_text(
                    lbl_ble_description,
                    "This watch is visible to nearby devices.");
                lv_label_set_text(lbl_ble_toggle, "Stop sharing");
                lv_obj_set_style_bg_color(
                    btn_ble_toggle, lv_color_hex(0xFF3B30), LV_PART_MAIN);
                break;
            case BLE_UI_STATE_CONNECTED:
                lv_label_set_text(lbl_ble_state, "Connected to a device");
                lv_obj_set_style_text_color(
                    lbl_ble_state, lv_color_hex(0x30D158), LV_PART_MAIN);
                lv_obj_set_style_text_color(
                    lbl_ble_icon, lv_color_hex(0x30D158), LV_PART_MAIN);
                lv_label_set_text(
                    lbl_ble_description,
                    "Watch data is available to the connected device.");
                lv_label_set_text(lbl_ble_toggle, "Disconnect");
                lv_obj_set_style_bg_color(
                    btn_ble_toggle, lv_color_hex(0x8E8E93), LV_PART_MAIN);
                break;
        }
    }

}

void ui_settings_set_brightness(uint8_t percent)
{
    current_brightness_percent = percent;
    if (lbl_brightness != NULL) {
        lv_label_set_text_fmt(lbl_brightness, "%u%%", percent);
    }
}

void ui_settings_set_display_timeout(uint32_t timeout_seconds)
{
    current_timeout_seconds = timeout_seconds;
    if (lbl_display_timeout == NULL) {
        return;
    }

    switch (timeout_seconds) {
        case 15:
            lv_label_set_text(lbl_display_timeout, "15 s");
            break;
        case 30:
            lv_label_set_text(lbl_display_timeout, "30 s");
            break;
        case 60:
            lv_label_set_text(lbl_display_timeout, "60 s");
            break;
        default:
            lv_label_set_text(lbl_display_timeout, "Never");
            break;
    }
}

void ui_settings_set_datetime(const char *time_text, const char *date_text)
{
    if (lbl_current_time != NULL) {
        lv_label_set_text(lbl_current_time,
                          time_text != NULL ? time_text : "--:--");
    }
    if (lbl_current_date != NULL) {
        lv_label_set_text(lbl_current_date,
                          date_text != NULL ? date_text : "Date not set");
    }
}

void ui_settings_set_time_format(bool use_24_hour)
{
    current_time_format_24h = use_24_hour;
    lv_obj_t *buttons[] = { btn_time_format_12h, btn_time_format_24h };
    const bool selected[] = { !use_24_hour, use_24_hour };
    for (size_t i = 0; i < 2; i++) {
        if (buttons[i] == NULL) {
            continue;
        }
        lv_obj_set_style_bg_color(
            buttons[i], lv_color_hex(selected[i] ? 0x00E5FF : 0x30343A),
            LV_PART_MAIN);
        lv_obj_t *label = lv_obj_get_child(buttons[i], 0);
        if (label != NULL) {
            lv_obj_set_style_text_color(
                label, selected[i] ? lv_color_black() : lv_color_white(),
                LV_PART_MAIN);
        }
    }
}
