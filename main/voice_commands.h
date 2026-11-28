#ifndef VOICE_COMMANDS_H
#define VOICE_COMMANDS_H

#include <stddef.h>

typedef struct {
    int id;
    const char *spoken_phrase;
    const char *result_text;
} voice_command_t;

extern const voice_command_t voice_commands[];
extern const size_t voice_command_count;

const char *voice_command_text(int command_id);

#endif
