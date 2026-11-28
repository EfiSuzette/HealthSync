#pragma once

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VOICE_INPUT_NOT_READY = 0,
    VOICE_INPUT_IDLE,
    VOICE_INPUT_LISTENING_FOR_WAKE_WORD,
    VOICE_INPUT_LISTENING_FOR_COMMAND,
    VOICE_INPUT_RECOGNIZED,
    VOICE_INPUT_NOT_RECOGNIZED,
    VOICE_INPUT_SESSION_SAVING,
    VOICE_INPUT_SESSION_COMPLETE,
    VOICE_INPUT_STORAGE_ERROR,
    VOICE_INPUT_ERROR
} voice_input_state_t;

/* Call once during application startup. */
esp_err_t voice_input_init(void);

/* Start a symptom journal session and listen for configured commands. */
esp_err_t voice_input_start(void);

/* Finish and save the current symptom journal session. */
void voice_input_stop(void);

/* Poll these from the UI task. */
voice_input_state_t voice_input_get_state(void);
void voice_input_get_result(char *buffer, size_t buffer_size);
void voice_input_get_symptoms(char *buffer, size_t buffer_size);
uint32_t voice_input_get_session_id(void);
bool voice_input_has_valid_timestamp(void);

#ifdef __cplusplus
}
#endif
