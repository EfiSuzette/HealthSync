#ifndef VOICE_JOURNAL_H
#define VOICE_JOURNAL_H

#include "esp_err.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define VOICE_JOURNAL_MAX_PENDING 16
#define VOICE_JOURNAL_MAX_SYMPTOMS 4
#define VOICE_JOURNAL_ID_SIZE 16
#define VOICE_JOURNAL_CATALOG_VERSION 1

typedef struct {
    uint8_t entry_id[VOICE_JOURNAL_ID_SIZE];
    uint8_t catalog_version;
    uint64_t recorded_at_ms;
    int16_t utc_offset_minutes;
    uint8_t symptom_count;
    uint8_t symptom_codes[VOICE_JOURNAL_MAX_SYMPTOMS];
} voice_journal_entry_t;

esp_err_t voice_journal_init(void);
esp_err_t voice_journal_save(
    const uint8_t *symptom_codes,
    size_t symptom_count,
    uint64_t recorded_at_ms,
    int16_t utc_offset_minutes,
    voice_journal_entry_t *saved_entry);
esp_err_t voice_journal_get_oldest(voice_journal_entry_t *entry);
esp_err_t voice_journal_acknowledge(const uint8_t entry_id[VOICE_JOURNAL_ID_SIZE]);
size_t voice_journal_pending_count(void);

#endif
