#include "voice_commands.h"

const voice_command_t voice_commands[] = {
    { 1, "HEADACHE",             "Headache" },
    { 2, "DIZZINESS",            "Dizziness" },
    { 3, "NAUSEA",               "Nausea" },
    { 4, "STOP",                 "Stop" },
    { 5, "FEVER",                "Fever" },
    { 6, "COUGH",                "Cough" },
    { 7, "SORE THROAT",          "Sore throat" },
    { 8, "FATIGUE",              "Fatigue" },
    { 9, "CHEST PAIN",           "Chest pain" },
    { 10, "SHORTNESS OF BREATH", "Shortness of breath" },
    { 11, "DONE",                 "Done" },
};

const size_t voice_command_count =
    sizeof(voice_commands) / sizeof(voice_commands[0]);

const char *voice_command_text(int command_id)
{
    for (size_t i = 0; i < voice_command_count; i++) {
        if (voice_commands[i].id == command_id) {
            return voice_commands[i].result_text;
        }
    }

    return NULL;
}
