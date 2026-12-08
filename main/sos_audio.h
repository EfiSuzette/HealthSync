#ifndef SOS_AUDIO_H
#define SOS_AUDIO_H

#include "esp_err.h"
#include <stdbool.h>

esp_err_t sos_audio_init(void);
void sos_audio_set_active(bool active);

#endif // SOS_AUDIO_H
