#ifndef VOICE_INPUT_H
#define VOICE_INPUT_H

#include "esp_err.h"
#include <stddef.h>

typedef enum {
    VOICE_INPUT_NOT_READY = 0,
    VOICE_INPUT_INITIALIZING,
    VOICE_INPUT_READY,
    VOICE_INPUT_LISTENING,
    VOICE_INPUT_RECOGNIZED,
    VOICE_INPUT_NO_MATCH,
    VOICE_INPUT_ERROR
} voice_input_state_t;

esp_err_t voice_input_enter(void);
void voice_input_leave(void);
void voice_input_request_cancel(void);
esp_err_t voice_input_start(void);
void voice_input_cancel(void);
voice_input_state_t voice_input_get_state(void);
void voice_input_get_result(char *buffer, size_t buffer_size);

#endif
