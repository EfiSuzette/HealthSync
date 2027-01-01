#include "ui_voice.h"

#include "ui_components.h"
#include "voice_input.h"
#include "voice_journal.h"
#include "nvs.h"

#include <stdbool.h>
#include <stdint.h>
#include <sys/time.h>
#include <string.h>

#define VOICE_SYMPTOM_LIMIT 4
#define VOICE_SYMPTOM_TEXT_SIZE 32
#define VOICE_LIST_WIDTH 328
#define VOICE_LIST_HEIGHT 100
#define VOICE_BUTTON_WIDTH 318
#define VOICE_BUTTON_HEIGHT 70
#define VOICE_SIDE_BUTTON_WIDTH 153

typedef enum {
    VOICE_UI_LOADING,
    VOICE_UI_READY,
    VOICE_UI_LISTENING,
    VOICE_UI_COLLECTED,
    VOICE_UI_NO_MATCH,
    VOICE_UI_SAVE_NOTICE,
    VOICE_UI_SAVE_FULL,
    VOICE_UI_SAVE_ERROR,
    VOICE_UI_UNAVAILABLE
} voice_ui_state_t;

static lv_obj_t *s_status_label;
static lv_obj_t *s_list_box;
static lv_obj_t *s_empty_label;
static lv_obj_t *s_symptom_labels[VOICE_SYMPTOM_LIMIT];
static lv_obj_t *s_buttons[3];
static lv_obj_t *s_button_labels[3];
static char s_symptoms[VOICE_SYMPTOM_LIMIT][VOICE_SYMPTOM_TEXT_SIZE];
static size_t s_symptom_count;
static voice_ui_state_t s_ui_state = VOICE_UI_LOADING;
static voice_ui_state_t s_layout_state = VOICE_UI_UNAVAILABLE;
static bool s_layout_initialized;
static bool s_result_consumed;
static bool s_preserve_capture_on_reload;
static bool s_synced_notice;
static bool s_status_is_alert;
static ui_event_cb_t s_return_to_apps_callback;
static ui_event_cb_t s_open_bluetooth_settings_callback;
static ui_event_cb_t s_screen_unload_callback;

static void button_cb(lv_event_t *event);

static void set_text_if_changed(lv_obj_t *label, const char *text)
{
    const char *current = lv_label_get_text(label);
    if (current == NULL || strcmp(current, text) != 0) {
        lv_label_set_text(label, text);
    }
}

static void set_status_alert(bool alert)
{
    if (s_status_is_alert == alert) {
        return;
    }
    s_status_is_alert = alert;
    lv_obj_set_style_text_color(
        s_status_label, alert ? lv_color_hex(0xFF4D4D) : lv_color_white(),
        LV_PART_MAIN);
}

static void set_button(size_t index, const char *text, bool visible)
{
    if (index >= 3 || s_buttons[index] == NULL) {
        return;
    }
    set_text_if_changed(s_button_labels[index], text);
    // Buttons change width between layouts, so recenter their labels afterward.
    lv_obj_align(s_button_labels[index], LV_ALIGN_CENTER, 0, 0);
    if (visible) {
        lv_obj_clear_flag(s_buttons[index], LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(s_buttons[index], LV_OBJ_FLAG_HIDDEN);
    }
}

static void place_upper_button(size_t index, int32_t x_offset)
{
    lv_obj_set_size(s_buttons[index], VOICE_BUTTON_WIDTH, VOICE_BUTTON_HEIGHT);
    // Keep upper actions on one shared row across every active screen state.
    lv_obj_align(s_buttons[index], LV_ALIGN_BOTTOM_MID, x_offset, -107);
}

static void place_lower_button(size_t index)
{
    lv_obj_set_size(s_buttons[index], VOICE_BUTTON_WIDTH, VOICE_BUTTON_HEIGHT);
    // The lower action always uses this anchor, including single-action states.
    lv_obj_align(s_buttons[index], LV_ALIGN_BOTTOM_MID, 0, -25);
}

static void layout_collected_buttons(void)
{
    lv_obj_set_size(
        s_buttons[0], VOICE_SIDE_BUTTON_WIDTH, VOICE_BUTTON_HEIGHT);
    lv_obj_align(s_buttons[0], LV_ALIGN_BOTTOM_LEFT, 25, -107);
    lv_obj_set_size(
        s_buttons[1], VOICE_SIDE_BUTTON_WIDTH, VOICE_BUTTON_HEIGHT);
    lv_obj_align(s_buttons[1], LV_ALIGN_BOTTOM_RIGHT, -25, -107);
    place_lower_button(2);
    set_button(0, "ADD", true);
    set_button(1, "DELETE", true);
    set_button(2, "SAVE ENTRY", true);
}

static void layout_two_full_buttons(const char *upper, const char *lower)
{
    place_upper_button(0, 0);
    place_lower_button(1);
    set_button(0, upper, true);
    set_button(1, lower, true);
    set_button(2, "", false);
}

static void layout_buttons(void)
{
    if (s_layout_initialized && s_layout_state == s_ui_state) {
        return;
    }

    for (size_t i = 0; i < 3; i++) {
        lv_obj_align(s_buttons[i], LV_ALIGN_BOTTOM_MID, 0, -25);
    }

    switch (s_ui_state) {
    case VOICE_UI_LOADING:
    case VOICE_UI_LISTENING:
        set_button(0, "", false);
        set_button(1, "", false);
        set_button(2, "", false);
        break;
    case VOICE_UI_READY:
        place_upper_button(0, 0);
        place_lower_button(1);
        set_button(0, "START", true);
        set_button(1, "CANCEL", true);
        set_button(2, "", false);
        break;
    case VOICE_UI_NO_MATCH:
        if (s_symptom_count == 0) {
            place_upper_button(0, 0);
            place_lower_button(1);
            set_button(0, "ADD", true);
            set_button(1, "CANCEL", true);
            set_button(2, "", false);
        } else {
            layout_collected_buttons();
        }
        break;
    case VOICE_UI_COLLECTED:
        layout_collected_buttons();
        break;
    case VOICE_UI_SAVE_NOTICE:
    case VOICE_UI_UNAVAILABLE:
        place_upper_button(0, 0);
        set_button(0,
                   s_ui_state == VOICE_UI_SAVE_NOTICE ? "OK" : "RETURN",
                   true);
        set_button(1, "", false);
        set_button(2, "", false);
        break;
    case VOICE_UI_SAVE_FULL:
        layout_two_full_buttons("SETTINGS", "CANCEL");
        break;
    case VOICE_UI_SAVE_ERROR:
        layout_two_full_buttons("RETRY", "CANCEL");
        break;
    }

    s_layout_state = s_ui_state;
    s_layout_initialized = true;
}

static void render_symptoms(void)
{
    if (s_list_box == NULL) {
        return;
    }

    lv_obj_add_flag(s_empty_label, LV_OBJ_FLAG_HIDDEN);
    for (size_t i = 0; i < VOICE_SYMPTOM_LIMIT; i++) {
        if (i < s_symptom_count) {
            set_text_if_changed(s_symptom_labels[i], s_symptoms[i]);
            lv_obj_clear_flag(s_symptom_labels[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_symptom_labels[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_symptom_count == 0) {
        lv_obj_clear_flag(s_empty_label, LV_OBJ_FLAG_HIDDEN);
        set_text_if_changed(
            s_empty_label, "No symptoms added yet.");
    } else {
        lv_obj_scroll_to_view(
            s_symptom_labels[s_symptom_count - 1], LV_ANIM_OFF);
    }
}

static void add_symptom(const char *symptom)
{
    for (size_t i = 0; i < s_symptom_count; i++) {
        if (strcmp(s_symptoms[i], symptom) == 0) {
            return; // Keep each symptom once in this entry.
        }
    }
    if (s_symptom_count < VOICE_SYMPTOM_LIMIT) {
        strlcpy(s_symptoms[s_symptom_count], symptom,
                sizeof(s_symptoms[s_symptom_count]));
        s_symptom_count++;
        render_symptoms();
    }
}

static void return_to_apps(lv_event_t *event)
{
    if (s_return_to_apps_callback != NULL) {
        s_return_to_apps_callback(event);
    }
}

static void reset_capture(void)
{
    memset(s_symptoms, 0, sizeof(s_symptoms));
    s_symptom_count = 0;
    s_result_consumed = true; // Ignore any result left from an earlier visit.
    render_symptoms();
}

static uint8_t symptom_code_for_label(const char *label)
{
    static const char *const labels[] = {
        "Headache", "Fever", "Cough", "Nausea", "Stomach ache",
        "Sore throat", "Dizziness", "Runny nose", "Blocked nose",
        "Sneezing", "Body ache", "Fatigue", "Vomiting", "Diarrhoea",
        "Chest pain", "Back pain", "Shortness of breath",
        "Loss of appetite", "Bloating", "Muscle pain", "Joint pain",
        "Palpitations"
    };
    for (size_t i = 0; i < sizeof(labels) / sizeof(labels[0]); i++) {
        if (strcmp(label, labels[i]) == 0) {
            return (uint8_t)(i + 1);
        }
    }
    return 0;
}

static void save_current_entry(void)
{
    uint8_t symptom_codes[VOICE_SYMPTOM_LIMIT];
    for (size_t i = 0; i < s_symptom_count; i++) {
        symptom_codes[i] = symptom_code_for_label(s_symptoms[i]);
        if (symptom_codes[i] == 0) {
            s_ui_state = VOICE_UI_SAVE_ERROR;
            return;
        }
    }

    uint64_t recorded_at_ms = 0;
    int16_t utc_offset_minutes = 480; // The watch default timezone is MYT.
    struct timeval now;
    if (gettimeofday(&now, NULL) == 0 && now.tv_sec >= 946684800) {
        recorded_at_ms = (uint64_t)now.tv_sec * 1000ULL +
            (uint64_t)(now.tv_usec / 1000);
    }

    voice_journal_entry_t saved_entry;
    esp_err_t err = voice_journal_save(
        symptom_codes, s_symptom_count, recorded_at_ms,
        utc_offset_minutes, &saved_entry);
    if (err == ESP_OK) {
        s_ui_state = VOICE_UI_SAVE_NOTICE;
    } else if (err == ESP_ERR_NVS_NOT_ENOUGH_SPACE) {
        s_ui_state = VOICE_UI_SAVE_FULL;
    } else {
        s_ui_state = VOICE_UI_SAVE_ERROR;
    }
}

static void button_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) != LV_EVENT_CLICKED) {
        return;
    }

    size_t index = (size_t)(uintptr_t)lv_event_get_user_data(event);
    if (s_ui_state == VOICE_UI_READY) {
        if (index == 0) {
            s_result_consumed = false;
            voice_input_start();
        } else if (index == 1) {
            voice_input_cancel();
            return_to_apps(event);
        }
    } else if (s_ui_state == VOICE_UI_NO_MATCH && s_symptom_count == 0) {
        if (index == 0) {
            s_result_consumed = false;
            voice_input_start();
        } else if (index == 1) {
            return_to_apps(event);
        }
    } else if (s_ui_state == VOICE_UI_COLLECTED ||
               (s_ui_state == VOICE_UI_NO_MATCH && s_symptom_count > 0)) {
        if (index == 0 && s_symptom_count < VOICE_SYMPTOM_LIMIT) {
            s_synced_notice = false;
            s_result_consumed = false;
            voice_input_start();
        } else if (index == 1 && s_symptom_count > 0) {
            s_synced_notice = false;
            s_symptom_count--; // DELETE removes the most recent symptom.
            memset(s_symptoms[s_symptom_count], 0,
                   sizeof(s_symptoms[s_symptom_count]));
            render_symptoms();
            if (s_symptom_count == 0) {
                s_ui_state = VOICE_UI_READY;
            }
        } else if (index == 2) {
            save_current_entry();
        }
    } else if (s_ui_state == VOICE_UI_SAVE_FULL) {
        if (index == 0) {
            s_preserve_capture_on_reload = true;
            if (s_open_bluetooth_settings_callback != NULL) {
                s_open_bluetooth_settings_callback(event);
            }
        } else if (index == 1) {
            return_to_apps(event);
        }
    } else if (s_ui_state == VOICE_UI_SAVE_ERROR) {
        if (index == 0) {
            save_current_entry();
        } else if (index == 1) {
            return_to_apps(event);
        }
    } else if (s_ui_state == VOICE_UI_SAVE_NOTICE ||
               s_ui_state == VOICE_UI_UNAVAILABLE) {
        voice_input_cancel();
        return_to_apps(event);
    }

    ui_voice_refresh();
}

static void voice_screen_event_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_SCREEN_UNLOAD_START) {
        // Stop capture as soon as any navigation begins away from this screen.
        voice_input_request_cancel();
        if (s_screen_unload_callback != NULL) {
            s_screen_unload_callback(event);
        }
    } else if (lv_event_get_code(event) == LV_EVENT_SCREEN_LOADED) {
        s_layout_initialized = false;
        if (s_preserve_capture_on_reload) {
            s_preserve_capture_on_reload = false;
            if (voice_journal_pending_count() < VOICE_JOURNAL_MAX_PENDING) {
                s_ui_state = VOICE_UI_COLLECTED;
                s_synced_notice = true;
            } else {
                s_ui_state = VOICE_UI_SAVE_FULL;
                s_synced_notice = false;
            }
        } else {
            s_ui_state = VOICE_UI_LOADING;
            s_synced_notice = false;
            reset_capture();
        }
        // Keep model setup in the existing screen-loaded lifecycle.
        voice_input_enter();
    }
}

lv_obj_t *ui_voice_create(
    ui_event_cb_t gesture_back_callback,
    ui_event_cb_t return_to_apps_callback,
    ui_event_cb_t open_bluetooth_settings_callback,
    ui_event_cb_t screen_unload_callback)
{
    s_return_to_apps_callback = return_to_apps_callback;
    s_open_bluetooth_settings_callback = open_bluetooth_settings_callback;
    s_screen_unload_callback = screen_unload_callback;
    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, lv_color_black(), LV_PART_MAIN);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    if (gesture_back_callback != NULL) {
        lv_obj_add_event_cb(
            screen, gesture_back_callback, LV_EVENT_GESTURE, NULL);
    }
    lv_obj_add_event_cb(
        screen, voice_screen_event_cb, LV_EVENT_SCREEN_LOADED, NULL);
    lv_obj_add_event_cb(
        screen, voice_screen_event_cb, LV_EVENT_SCREEN_UNLOAD_START, NULL);

    ui_components_create_header_bar(screen, "VOICE SYMPTOMS");

    s_status_label = lv_label_create(screen);
    lv_obj_set_width(s_status_label, 368);
    lv_label_set_long_mode(s_status_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(
        s_status_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(
        s_status_label, lv_color_white(), LV_PART_MAIN);
    // The header starts at y=15 and is 48 px tall; leave 25 px below it.
    lv_obj_align(s_status_label, LV_ALIGN_TOP_MID, 0, 88);

    // A bounded scroll area keeps longer entries readable above the controls.
    s_list_box = lv_obj_create(screen);
    lv_obj_set_size(s_list_box, VOICE_LIST_WIDTH, VOICE_LIST_HEIGHT);
    // Lower the box 10 px to clear the status text above it.
    lv_obj_align(s_list_box, LV_ALIGN_TOP_MID, 0, 160);
    ui_components_apply_card_style(s_list_box);
    // Use a lighter, opaque surface so the scroll area stands out from black.
    lv_obj_set_style_bg_color(
        s_list_box, lv_color_hex(0x30343A), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_list_box, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_list_box, 12, LV_PART_MAIN);
    lv_obj_set_flex_flow(s_list_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_list_box, 4, LV_PART_MAIN);
    lv_obj_set_scroll_dir(s_list_box, LV_DIR_VER);
    lv_obj_add_flag(s_list_box, LV_OBJ_FLAG_SCROLLABLE);

    s_empty_label = lv_label_create(s_list_box);
    lv_obj_set_width(s_empty_label, VOICE_LIST_WIDTH - 24);
    lv_obj_set_style_text_color(
        s_empty_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_align(
        s_empty_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);

    for (size_t i = 0; i < VOICE_SYMPTOM_LIMIT; i++) {
        s_symptom_labels[i] = lv_label_create(s_list_box);
        lv_obj_set_width(s_symptom_labels[i], VOICE_LIST_WIDTH - 24);
        lv_obj_set_style_text_color(
            s_symptom_labels[i], lv_color_white(), LV_PART_MAIN);
        lv_obj_set_style_text_align(
            s_symptom_labels[i], LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_obj_add_flag(s_symptom_labels[i], LV_OBJ_FLAG_HIDDEN);
    }

    for (size_t i = 0; i < 3; i++) {
        s_buttons[i] = lv_btn_create(screen);
        lv_obj_set_size(s_buttons[i], VOICE_BUTTON_WIDTH, VOICE_BUTTON_HEIGHT);
        lv_obj_set_style_bg_color(
            s_buttons[i], lv_color_hex(0x0066CC), LV_PART_MAIN);
        lv_obj_set_style_radius(s_buttons[i], 16, LV_PART_MAIN);
        lv_obj_set_style_shadow_width(s_buttons[i], 0, LV_PART_MAIN);
        lv_obj_add_flag(s_buttons[i], LV_OBJ_FLAG_GESTURE_BUBBLE);
        lv_obj_add_event_cb(
            s_buttons[i], button_cb, LV_EVENT_CLICKED,
            (void *)(uintptr_t)i);
        s_button_labels[i] = lv_label_create(s_buttons[i]);
        lv_obj_set_style_text_color(
            s_button_labels[i], lv_color_white(), LV_PART_MAIN);
        if (i == 1) {
            lv_obj_set_width(s_button_labels[i], VOICE_SIDE_BUTTON_WIDTH);
            lv_obj_set_style_text_align(
                s_button_labels[i], LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        }
        lv_obj_center(s_button_labels[i]);
    }

    reset_capture();
    ui_voice_refresh();
    return screen;
}

bool ui_voice_back_gesture_allowed(void)
{
    return s_ui_state == VOICE_UI_READY;
}

void ui_voice_refresh(void)
{
    if (s_status_label == NULL) {
        return;
    }

    voice_input_state_t voice_state = voice_input_get_state();
    char result[64];
    voice_input_get_result(result, sizeof(result));

    bool keep_save_state = s_ui_state == VOICE_UI_SAVE_NOTICE ||
        s_ui_state == VOICE_UI_SAVE_FULL ||
        s_ui_state == VOICE_UI_SAVE_ERROR;
    if (!keep_save_state) {
        if (voice_state == VOICE_INPUT_INITIALIZING) {
            s_ui_state = VOICE_UI_LOADING;
            lv_obj_add_flag(s_list_box, LV_OBJ_FLAG_HIDDEN);
            set_text_if_changed(
                s_status_label, "Initializing... \nPlease wait...");
        } else if (voice_state == VOICE_INPUT_LISTENING) {
            s_ui_state = VOICE_UI_LISTENING;
            lv_obj_clear_flag(s_list_box, LV_OBJ_FLAG_HIDDEN);
            set_text_if_changed(s_status_label, "Listening...");
        } else if (voice_state == VOICE_INPUT_ERROR ||
                   voice_state == VOICE_INPUT_NOT_READY) {
            s_ui_state = VOICE_UI_UNAVAILABLE;
            lv_obj_add_flag(s_list_box, LV_OBJ_FLAG_HIDDEN);
            set_text_if_changed(
                s_status_label, "Voice input unavailable.");
        } else if (voice_state == VOICE_INPUT_NO_MATCH) {
            s_ui_state = VOICE_UI_NO_MATCH;
            lv_obj_clear_flag(s_list_box, LV_OBJ_FLAG_HIDDEN);
            set_text_if_changed(
                s_status_label, "No match. Please try again.");
        } else if (voice_state == VOICE_INPUT_RECOGNIZED) {
            if (!s_result_consumed) {
                add_symptom(result);
                s_result_consumed = true;
            }
            s_ui_state = s_symptom_count > 0
                ? VOICE_UI_COLLECTED
                : VOICE_UI_READY;
            lv_obj_clear_flag(s_list_box, LV_OBJ_FLAG_HIDDEN);
            set_text_if_changed(
                s_status_label,
                s_symptom_count > 0
                    ? "Symptom added."
                    : "Tap START to begin");
        } else {
            s_ui_state = s_symptom_count > 0
                ? VOICE_UI_COLLECTED
                : VOICE_UI_READY;
            lv_obj_clear_flag(s_list_box, LV_OBJ_FLAG_HIDDEN);
            set_text_if_changed(
                s_status_label,
                s_symptom_count > 0
                    ? "Symptom added."
                    : "Tap START to begin");
        }
    }

    if (s_ui_state == VOICE_UI_SAVE_NOTICE) {
        lv_obj_clear_flag(s_list_box, LV_OBJ_FLAG_HIDDEN);
        set_text_if_changed(s_status_label, "Entry saved.");
    } else if (s_ui_state == VOICE_UI_SAVE_FULL) {
        lv_obj_clear_flag(s_list_box, LV_OBJ_FLAG_HIDDEN);
        set_text_if_changed(s_status_label, "Journal storage is full.");
    } else if (s_ui_state == VOICE_UI_SAVE_ERROR) {
        lv_obj_clear_flag(s_list_box, LV_OBJ_FLAG_HIDDEN);
        set_text_if_changed(s_status_label, "Could not save entry.");
    } else if (s_ui_state == VOICE_UI_COLLECTED &&
               s_synced_notice && s_symptom_count > 0) {
        set_text_if_changed(s_status_label, "Space available. Save entry.");
    }

    set_status_alert(s_ui_state == VOICE_UI_SAVE_FULL ||
                     s_ui_state == VOICE_UI_SAVE_ERROR);
    layout_buttons();
}
