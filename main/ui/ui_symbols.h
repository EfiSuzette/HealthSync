#ifndef UI_SYMBOLS_H
#define UI_SYMBOLS_H

#include "lvgl.h"

LV_FONT_DECLARE(lv_fontawesome_watch_26);
LV_FONT_DECLARE(lv_fontawesome_watch_32);

/* UTF-8 escapes keep the private-use glyphs independent of source-file encoding. */
#define UI_SYMBOL_MICROPHONE "\xEF\x84\xB0"
#define UI_SYMBOL_HEART       "\xEF\x80\x84"
#define UI_SYMBOL_TEMP_EMPTY  "\xEF\x8B\x8B"
#define UI_SYMBOL_SHOE_PRINTS "\xEF\x95\x8B"
#define UI_SYMBOL_DROPLET     "\xEF\x81\x83"

#endif
