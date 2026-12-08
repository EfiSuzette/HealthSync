#include "ui_apps.h"

#include <stdbool.h>
#include <stddef.h>

#include "lvgl.h"
#include "ui_symbols.h"

typedef struct {
    const char *title;
    const char *symbol;
    const lv_font_t *symbol_font;
    lv_color_t color;
    ui_event_cb_t callback;
} app_tile_t;

#define APP_TILE_COUNT 6
#define APP_TILE_HEIGHT 136
#define APP_TILE_ROW_SPACING 150

static bool apps_gesture_seen;
static ui_event_cb_t app_tile_callbacks[APP_TILE_COUNT];

static void app_tile_input_cb(lv_event_t *event)
{
    lv_event_code_t code = lv_event_get_code(event);

    if (code == LV_EVENT_PRESSED) {
        apps_gesture_seen = false;
        return;
    }

    if (code == LV_EVENT_CLICKED && !apps_gesture_seen) {
        ui_event_cb_t *callback = lv_event_get_user_data(event);
        if (callback != NULL && *callback != NULL) {
            (*callback)(event);
        }
    }
}

static void apps_gesture_guard_cb(lv_event_t *event)
{
    if (lv_event_get_code(event) == LV_EVENT_GESTURE) {
        apps_gesture_seen = true;
    }
}

static void create_app_tile(
    lv_obj_t *screen,
    const app_tile_t *tile,
    size_t index,
    lv_coord_t x,
    lv_coord_t y)
{
    lv_obj_t *button = lv_btn_create(screen);
    lv_obj_set_size(button, 112, APP_TILE_HEIGHT);
    lv_obj_set_pos(button, x, y);
    lv_obj_set_style_bg_color(
        button, lv_color_hex(0x12141A), LV_PART_MAIN);
    lv_obj_set_style_radius(button, 14, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(button, 0, LV_PART_MAIN);
    lv_obj_add_flag(button, LV_OBJ_FLAG_GESTURE_BUBBLE);

    lv_obj_add_event_cb(
        button, app_tile_input_cb, LV_EVENT_PRESSED,
        &app_tile_callbacks[index]);
    lv_obj_add_event_cb(
        button, app_tile_input_cb, LV_EVENT_CLICKED,
        &app_tile_callbacks[index]);

    lv_obj_t *icon = lv_label_create(button);
    lv_label_set_text(icon, tile->symbol);
    if (tile->symbol_font != NULL) {
        lv_obj_set_style_text_font(icon, tile->symbol_font, LV_PART_MAIN);
    } else {
        // LVGL's built-in symbols have a matching 32 px glyph set enabled.
        lv_obj_set_style_text_font(
            icon, &lv_font_montserrat_32, LV_PART_MAIN);
    }
    lv_obj_set_style_text_color(icon, tile->color, LV_PART_MAIN);
    lv_obj_align(icon, LV_ALIGN_TOP_MID, 0, 12);

    lv_obj_t *title = lv_label_create(button);
    lv_label_set_text(title, tile->title);
    lv_obj_set_width(title, 104);
    lv_label_set_long_mode(title, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(title, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_BOTTOM_MID, 0, -4);
}

lv_obj_t *ui_apps_create(
    const ui_apps_navigation_t *navigation,
    ui_event_cb_t gesture_callback)
{
    if (navigation == NULL) {
        return NULL;
    }

    lv_obj_t *screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen, lv_color_black(), LV_PART_MAIN);

    if (gesture_callback != NULL) {
        /* Record the swipe before navigation changes the active screen. */
        lv_obj_add_event_cb(
            screen, apps_gesture_guard_cb, LV_EVENT_GESTURE, NULL);
        lv_obj_add_event_cb(
            screen, gesture_callback, LV_EVENT_GESTURE, NULL);
    }

    const app_tile_t tiles[] = {
        {
            "PPG", UI_SYMBOL_HEART, &lv_fontawesome_watch_32,
            lv_color_hex(0xFF3B30),
            navigation->open_ppg
        },
        {
            "TEMP", UI_SYMBOL_TEMP_EMPTY, &lv_fontawesome_watch_32,
            lv_color_hex(0xFF9500),
            navigation->open_temperature
        },
        {
            "IMU", LV_SYMBOL_GPS, NULL, lv_color_hex(0x30D158),
            navigation->open_motion
        },
        {
            "SOS", LV_SYMBOL_WARNING, NULL, lv_color_hex(0xFF3B30),
            navigation->open_sos
        },
        {
            "VOICE", UI_SYMBOL_MICROPHONE, &lv_fontawesome_watch_32,
            lv_color_hex(0xBF9BFF),
            navigation->open_voice
        },
        {
            "SET", LV_SYMBOL_SETTINGS, NULL, lv_color_hex(0x00E5FF),
            navigation->open_settings
        }
    };

    /* Six apps use two rows of three tappable tiles on the watch display. */
    for (size_t i = 0; i < sizeof(tiles) / sizeof(tiles[0]); i++) {
        lv_coord_t column = (lv_coord_t)(i % 3);
        lv_coord_t row = (lv_coord_t)(i / 3);
        app_tile_callbacks[i] = tiles[i].callback;

        create_app_tile(
            screen,
            &tiles[i],
            i,
            8 + column * 120,
            82 + row * APP_TILE_ROW_SPACING);
    }

    return screen;
}
