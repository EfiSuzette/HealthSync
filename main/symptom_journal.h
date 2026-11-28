#ifndef SYMPTOM_JOURNAL_H
#define SYMPTOM_JOURNAL_H

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define SYMPTOM_JOURNAL_MAX_SESSIONS 8
#define SYMPTOM_JOURNAL_MAX_SYMPTOMS 32

typedef struct {
    uint32_t session_id;
    uint64_t timestamp_ms;
    uint8_t symptom_count;
    uint8_t symptom_ids[SYMPTOM_JOURNAL_MAX_SYMPTOMS];
} symptom_journal_record_t;

typedef enum {
    SYMPTOM_JOURNAL_SYNC_NONE,
    SYMPTOM_JOURNAL_SYNC_PENDING,
    SYMPTOM_JOURNAL_SYNCED
} symptom_journal_sync_state_t;

esp_err_t symptom_journal_init(void);
esp_err_t symptom_journal_save_session(
    const uint8_t *symptom_ids,
    size_t symptom_count,
    uint64_t timestamp_ms,
    uint32_t *session_id);
size_t symptom_journal_pending_count(void);
esp_err_t symptom_journal_get_pending(
    size_t index,
    symptom_journal_record_t *record);
esp_err_t symptom_journal_acknowledge(uint32_t session_id);
symptom_journal_sync_state_t symptom_journal_latest_state(uint32_t *session_id);

#endif
