#include "ui_voice.h"

#include <string.h>

#include "esp_log.h"
#include "voice_input.h"
#include "ui_components.h"
#include "ble_telemetry.h"

static const char *TAG = "UI_VOICE";

static lv_obj_t *lbl_status = NULL;
static lv_obj_t *lbl_result = NULL;
static lv_obj_t *btn_listen = NULL;
static lv_obj_t *lbl_listen = NULL;

static voice_input_state_t last_state = (voice_input_state_t)-1;
static char last_result[32] = "";

static bool state_is_listening(voice_input_state_t state)
{
    return state == VOICE_INPUT_LISTENING_FOR_WAKE_WORD ||
           state == VOICE_INPUT_LISTENING_FOR_COMMAND;
}

static void voice_button_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }

    voice_input_state_t state = voice_input_get_state();

    if (state_is_listening(state)) {
        voice_input_stop();
        ble_telemetry_notify_voice_text("Done");
    } else {
        esp_err_t err = voice_input_start();
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Could not start voice input: %s",
                     esp_err_to_name(err));
        }
    }

    ui_voice_refresh();
}

static void voice_screen_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_SCREEN_UNLOADED) {
        return;
    }

    if (state_is_listening(voice_input_get_state())) {
        voice_input_stop();
    }
}

lv_obj_t *ui_voice_create(
    ui_event_cb_t back_callback,
    ui_event_cb_t gesture_back_callback)
{
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, lv_color_black(), LV_PART_MAIN);

    if (gesture_back_callback != NULL) {
        lv_obj_add_event_cb(
            screen, gesture_back_callback, LV_EVENT_GESTURE, NULL);
    }

    lv_obj_add_event_cb(
        screen, voice_screen_event_cb, LV_EVENT_ALL, NULL);

    ui_components_create_header_bar(
        screen, "VOICE CONTROL", back_callback);

    lv_obj_t *card = lv_obj_create(screen);
    lv_obj_set_size(card, 344, 330);
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, 90);
    ui_components_apply_card_style(card);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *header = lv_label_create(card);
    lv_label_set_text(header, "VOICE ASSISTANT");
    lv_obj_set_style_text_color(
        header, lv_color_hex(0xBF9BFF), LV_PART_MAIN);
    lv_obj_align(header, LV_ALIGN_TOP_MID, 0, 12);

    lbl_status = lv_label_create(card);
    lv_obj_set_width(lbl_status, 300);
    lv_label_set_long_mode(lbl_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(
        lbl_status, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        lbl_status, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(lbl_status, LV_ALIGN_TOP_MID, 0, 62);

    lbl_result = lv_label_create(card);
    lv_obj_set_width(lbl_result, 300);
    lv_label_set_long_mode(lbl_result, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(
        lbl_result, lv_color_hex(0x30D158), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        lbl_result, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(lbl_result, LV_ALIGN_TOP_MID, 0, 116);

    lv_obj_t *commands = lv_label_create(card);
    lv_obj_set_width(commands, 300);
    lv_label_set_long_mode(commands, LV_LABEL_LONG_WRAP);
    lv_label_set_text(
        commands,
        "Say “Hi ESP”, then: Headache, Dizziness, Nausea, or Stop.");
    lv_obj_set_style_text_color(
        commands, lv_color_hex(0x888899), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        commands, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(commands, LV_ALIGN_TOP_MID, 0, 164);

    btn_listen = lv_btn_create(card);
    lv_obj_set_size(btn_listen, 240, 56);
    lv_obj_align(btn_listen, LV_ALIGN_BOTTOM_MID, 0, -16);
    lv_obj_set_style_bg_color(
        btn_listen, lv_color_hex(0x6A3FC8), LV_PART_MAIN);
    lv_obj_set_style_radius(btn_listen, 16, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(btn_listen, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(
        btn_listen, voice_button_cb, LV_EVENT_CLICKED, NULL);

    lbl_listen = lv_label_create(btn_listen);
    lv_label_set_text(lbl_listen, "START LISTENING");
    lv_obj_set_style_text_color(
        lbl_listen, lv_color_white(), LV_PART_MAIN);
    lv_obj_center(lbl_listen);

    ui_voice_refresh();
    return screen;
}

void ui_voice_refresh(void)
{
    if (lbl_status == NULL || lbl_result == NULL ||
        btn_listen == NULL || lbl_listen == NULL) {
        return;
    }

    voice_input_state_t state = voice_input_get_state();
    char result[32] = "";
    voice_input_get_result(result, sizeof(result));

    if (state == last_state && strcmp(result, last_result) == 0) {
        return;
    }

    last_state = state;
    strlcpy(last_result, result, sizeof(last_result));

    switch (state) {
        case VOICE_INPUT_NOT_READY:
            lv_label_set_text(lbl_status, "Voice input is not initialized.");
            lv_label_set_text(lbl_result, "");
            lv_label_set_text(lbl_listen, "UNAVAILABLE");
            lv_obj_add_state(btn_listen, LV_STATE_DISABLED);
            break;

        case VOICE_INPUT_IDLE:
            lv_label_set_text(
                lbl_status, "Ready. Tap Start, then say “Hi ESP”.");
            lv_label_set_text(lbl_result, "");
            lv_label_set_text(lbl_listen, "START LISTENING");
            lv_obj_clear_state(btn_listen, LV_STATE_DISABLED);
            break;

        case VOICE_INPUT_LISTENING_FOR_WAKE_WORD:
            lv_label_set_text(
                lbl_status, "Listening for wake word: “Hi ESP”.");
            lv_label_set_text(lbl_result, "");
            lv_label_set_text(lbl_listen, "STOP LISTENING");
            lv_obj_clear_state(btn_listen, LV_STATE_DISABLED);
            break;

        case VOICE_INPUT_LISTENING_FOR_COMMAND:
            lv_label_set_text(
                lbl_status, "Wake word detected. Say a command.");
            lv_label_set_text(lbl_result, "");
            lv_label_set_text(lbl_listen, "STOP LISTENING");
            lv_obj_clear_state(btn_listen, LV_STATE_DISABLED);
            break;

        case VOICE_INPUT_RECOGNIZED:
            lv_label_set_text(lbl_status, "Command recognized:");
            lv_label_set_text(
                lbl_result, result[0] != '\0' ? result : "(no result)");
            lv_label_set_text(lbl_listen, "START LISTENING");
            lv_obj_clear_state(btn_listen, LV_STATE_DISABLED);
            break;

        case VOICE_INPUT_NOT_RECOGNIZED:
            lv_label_set_text(
                lbl_status, "Command not recognized. Tap to try again.");
            lv_label_set_text(lbl_result, "");
            lv_label_set_text(lbl_listen, "START LISTENING");
            lv_obj_clear_state(btn_listen, LV_STATE_DISABLED);
            break;

        case VOICE_INPUT_ERROR:
        default:
            lv_label_set_text(
                lbl_status, "Voice input error. Tap to try again.");
            lv_label_set_text(lbl_result, "");
            lv_label_set_text(lbl_listen, "TRY AGAIN");
            lv_obj_clear_state(btn_listen, LV_STATE_DISABLED);
            break;
    }
}