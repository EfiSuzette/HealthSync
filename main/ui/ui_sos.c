#include "ui_sos.h"

#include "esp_log.h"
#include "sos_manager.h"
#include "ui_components.h"

static const char *TAG = "UI_SOS";

static lv_obj_t *lbl_status = NULL;
static lv_obj_t *lbl_subtext = NULL;
static lv_obj_t *btn_primary = NULL;
static lv_obj_t *lbl_primary = NULL;
static lv_obj_t *btn_secondary = NULL;
static lv_obj_t *lbl_secondary = NULL;

static ui_action_cb_t refresh_ui = NULL;
static ui_action_cb_t return_from_sos = NULL;
static bool sos_gesture_seen;

static void sos_gesture_guard_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_GESTURE) {
        sos_gesture_seen = true;
    }
}

static void sos_primary_button_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_PRESSED) {
        sos_gesture_seen = false;
        return;
    }
    if (lv_event_get_code(event) != LV_EVENT_CLICKED || sos_gesture_seen) {
        return;
    }

    sos_state_t state = sos_get_state();
    esp_err_t err = ESP_OK;

    if (state == SOS_STATE_IDLE) {
        err = sos_request_manual_activation();
    } else if (state == SOS_STATE_FALL_CONFIRMATION_PENDING) {
        err = sos_confirm_fall_activation();
    } else if (state == SOS_STATE_ACTIVE) {
        err = sos_request_cancel();

        if (err == ESP_OK && return_from_sos != NULL) {
            return_from_sos();
        }
    }

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SOS primary action failed: %s", esp_err_to_name(err));
    }

    if (refresh_ui != NULL) {
        refresh_ui();
    }
}

static void sos_secondary_button_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_PRESSED) {
        sos_gesture_seen = false;
        return;
    }
    if (lv_event_get_code(event) != LV_EVENT_CLICKED || sos_gesture_seen) {
        return;
    }

    esp_err_t err = sos_request_cancel();

    if (err == ESP_OK) {
        if (return_from_sos != NULL) {
            return_from_sos();
        }
    } else {
        ESP_LOGE(TAG, "SOS cancel action failed: %s", esp_err_to_name(err));
    }

    if (refresh_ui != NULL) {
        refresh_ui();
    }
}

lv_obj_t *ui_sos_create(
    ui_event_cb_t gesture_back_callback,
    ui_action_cb_t refresh_callback,
    ui_action_cb_t return_callback)
{
    refresh_ui = refresh_callback;
    return_from_sos = return_callback;

    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, lv_color_black(), LV_PART_MAIN);

    // Suppress alert-button actions when a contact becomes a navigation swipe.
    lv_obj_add_event_cb(
        screen, sos_gesture_guard_cb, LV_EVENT_GESTURE, NULL);
    if (gesture_back_callback != NULL) {
        lv_obj_add_event_cb(
            screen, gesture_back_callback, LV_EVENT_GESTURE, NULL);
    }

    ui_components_create_header_bar(screen, "SOS");

    lv_obj_t *card = lv_obj_create(screen);
    lv_obj_set_size(card, 344, 360);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 68);
    ui_components_apply_card_style(card);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    // Flex layout keeps the vertical gaps consistent as SOS text changes.
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(
        card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
        LV_FLEX_ALIGN_CENTER);
    // Match PPG: place the first label 25 px below the top bar.
    lv_obj_set_style_pad_top(card, 20, LV_PART_MAIN);
    lv_obj_set_style_pad_row(card, 16, LV_PART_MAIN);

    lbl_status = lv_label_create(card);
    lv_obj_set_width(lbl_status, 320);
    lv_label_set_long_mode(lbl_status, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_status, "SYSTEM READY");
    lv_obj_set_style_text_color(
        lbl_status, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        lbl_status, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);

    lbl_subtext = lv_label_create(card);
    lv_obj_set_width(lbl_subtext, 320);
    lv_label_set_long_mode(lbl_subtext, LV_LABEL_LONG_WRAP);
    lv_label_set_text(
        lbl_subtext, "Tap ACTIVATE SOS to start an alert immediately.");
    lv_obj_set_style_text_color(
        lbl_subtext, lv_color_hex(0x888899), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        lbl_subtext, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);

    btn_primary = lv_btn_create(card);
    lv_obj_set_size(btn_primary, 280, 70);
    lv_obj_set_style_bg_color(
        btn_primary, lv_color_hex(0x901A1E), LV_PART_MAIN);
    lv_obj_set_style_radius(btn_primary, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn_primary, 0, LV_PART_MAIN);
    lv_obj_add_flag(btn_primary, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(
        btn_primary, sos_primary_button_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(
        btn_primary, sos_primary_button_cb, LV_EVENT_CLICKED, NULL);

    lbl_primary = lv_label_create(btn_primary);
    lv_label_set_text(lbl_primary, "ACTIVATE SOS");
    lv_obj_set_style_text_color(
        lbl_primary, lv_color_white(), LV_PART_MAIN);
    lv_obj_center(lbl_primary);

    btn_secondary = lv_btn_create(card);
    lv_obj_set_size(btn_secondary, 280, 70);
    lv_obj_set_style_bg_color(
        btn_secondary, lv_color_hex(0x30D158), LV_PART_MAIN);
    lv_obj_set_style_radius(btn_secondary, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn_secondary, 0, LV_PART_MAIN);
    lv_obj_add_flag(btn_secondary, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(
        btn_secondary, sos_secondary_button_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(
        btn_secondary, sos_secondary_button_cb, LV_EVENT_CLICKED, NULL);

    lbl_secondary = lv_label_create(btn_secondary);
    lv_label_set_text(lbl_secondary, "CANCEL");
    lv_obj_set_style_text_color(
        lbl_secondary, lv_color_white(), LV_PART_MAIN);
    lv_obj_center(lbl_secondary);

    return screen;
}

void ui_sos_render(bool initialized, sos_state_t state)
{
    if (lbl_status == NULL || lbl_subtext == NULL ||
        btn_primary == NULL || lbl_primary == NULL ||
        btn_secondary == NULL || lbl_secondary == NULL) {
        return;
    }

    if (!initialized) {
        lv_label_set_text(lbl_status, "SOS DISABLED");
        lv_obj_set_style_text_color(
            lbl_status, lv_color_hex(0x888899), LV_PART_MAIN);
        lv_label_set_text(lbl_subtext, "Failed to initialize SOS task.");
        lv_obj_add_flag(btn_primary, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(btn_secondary, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    switch (state) {
        case SOS_STATE_IDLE:
            lv_label_set_text(lbl_status, "SYSTEM READY");
            lv_obj_set_style_text_color(
                lbl_status, lv_color_white(), LV_PART_MAIN);
            lv_label_set_text(
                lbl_subtext,
                "Tap ACTIVATE SOS to start an alert immediately.");
            lv_label_set_text(lbl_primary, "ACTIVATE SOS");
            lv_obj_set_style_bg_color(
                btn_primary, lv_color_hex(0x901A1E), LV_PART_MAIN);
            lv_obj_clear_flag(btn_primary, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(btn_secondary, LV_OBJ_FLAG_HIDDEN);
            break;

        case SOS_STATE_FALL_SUSPECTED:
            lv_label_set_text(lbl_status, "FALL SUSPECTED!");
            lv_obj_set_style_text_color(
                lbl_status, lv_color_hex(0xFF9500), LV_PART_MAIN);
            lv_label_set_text(
                lbl_subtext, "Evaluating recovery motion (3s)...");
            lv_obj_add_flag(btn_primary, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(btn_secondary, LV_OBJ_FLAG_HIDDEN);
            break;

        case SOS_STATE_FALL_CONFIRMATION_PENDING: {
            uint8_t remaining = sos_get_countdown_remaining_sec();
            lv_label_set_text_fmt(
                lbl_status, "FALL DETECTED! (%ds)", remaining);
            lv_obj_set_style_text_color(
                lbl_status, lv_color_hex(0xFF9500), LV_PART_MAIN);
            lv_label_set_text(
                lbl_subtext,
                "Are you OK? Tap I'M OK or SOS will auto-activate.");
            lv_label_set_text(lbl_primary, "SEND SOS NOW");
            lv_obj_set_style_bg_color(
                btn_primary, lv_color_hex(0x901A1E), LV_PART_MAIN);
            lv_label_set_text(lbl_secondary, "I'M OK");
            lv_obj_set_style_bg_color(
                btn_secondary, lv_color_hex(0x30D158), LV_PART_MAIN);
            lv_obj_clear_flag(btn_primary, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(btn_secondary, LV_OBJ_FLAG_HIDDEN);
            break;
        }

        case SOS_STATE_ACTIVE:
            lv_label_set_text(lbl_status, "ALERT ACTIVE");
            lv_obj_set_style_text_color(
                lbl_status, lv_color_hex(0xFF3B30), LV_PART_MAIN);
            lv_label_set_text(
                lbl_subtext,
                "Emergency mode active. Reset alert to return to normal operation.");
            lv_label_set_text(lbl_primary, "RESET ALERT");
            lv_obj_set_style_bg_color(
                btn_primary, lv_color_hex(0xC65100), LV_PART_MAIN);
            lv_obj_clear_flag(btn_primary, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(btn_secondary, LV_OBJ_FLAG_HIDDEN);
            break;

        case SOS_STATE_UNINITIALIZED:
        default:
            break;
    }
}
