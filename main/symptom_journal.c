#include "symptom_journal.h"

#include <stdbool.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"

#define JOURNAL_NAMESPACE "symptomlog"
#define JOURNAL_KEY       "sessions"
#define JOURNAL_MAGIC     0x48534A31U

typedef struct {
    uint32_t magic;
    uint32_t next_session_id;
    uint32_t latest_session_id;
    uint8_t record_count;
    uint8_t latest_synced;
    symptom_journal_record_t records[SYMPTOM_JOURNAL_MAX_SESSIONS];
} journal_store_t;

static journal_store_t s_store;
static SemaphoreHandle_t s_mutex;

static esp_err_t persist_store(const journal_store_t *store)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(JOURNAL_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }

    err = nvs_set_blob(handle, JOURNAL_KEY, store, sizeof(*store));
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

esp_err_t symptom_journal_init(void)
{
    if (s_mutex == NULL) {
        s_mutex = xSemaphoreCreateMutex();
        if (s_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    nvs_handle_t handle;
    esp_err_t err = nvs_open(JOURNAL_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        memset(&s_store, 0, sizeof(s_store));
        s_store.magic = JOURNAL_MAGIC;
        s_store.next_session_id = 1;
        return persist_store(&s_store);
    }
    if (err != ESP_OK) {
        return err;
    }

    size_t size = sizeof(s_store);
    err = nvs_get_blob(handle, JOURNAL_KEY, &s_store, &size);
    nvs_close(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        memset(&s_store, 0, sizeof(s_store));
        s_store.magic = JOURNAL_MAGIC;
        s_store.next_session_id = 1;
        return persist_store(&s_store);
    }
    if (err != ESP_OK || size != sizeof(s_store) ||
        s_store.magic != JOURNAL_MAGIC ||
        s_store.record_count > SYMPTOM_JOURNAL_MAX_SESSIONS) {
        return ESP_ERR_INVALID_STATE;
    }
    return ESP_OK;
}

esp_err_t symptom_journal_save_session(
    const uint8_t *symptom_ids,
    size_t symptom_count,
    uint64_t timestamp_ms,
    uint32_t *session_id)
{
    if (symptom_ids == NULL || symptom_count == 0 ||
        symptom_count > SYMPTOM_JOURNAL_MAX_SYMPTOMS || s_mutex == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    // Never overwrite unsynced sessions when the bounded offline queue fills.
    if (s_store.record_count >= SYMPTOM_JOURNAL_MAX_SESSIONS) {
        xSemaphoreGive(s_mutex);
        return ESP_ERR_NO_MEM;
    }

    journal_store_t updated = s_store;
    symptom_journal_record_t *record =
        &updated.records[updated.record_count++];
    memset(record, 0, sizeof(*record));
    record->session_id = updated.next_session_id++;
    if (updated.next_session_id == 0) {
        updated.next_session_id = 1;
    }
    record->timestamp_ms = timestamp_ms;
    record->symptom_count = (uint8_t)symptom_count;
    memcpy(record->symptom_ids, symptom_ids, symptom_count);
    updated.latest_session_id = record->session_id;
    updated.latest_synced = 0;

    esp_err_t err = persist_store(&updated);
    if (err == ESP_OK) {
        s_store = updated;
        if (session_id != NULL) {
            *session_id = record->session_id;
        }
    }
    xSemaphoreGive(s_mutex);
    return err;
}

size_t symptom_journal_pending_count(void)
{
    if (s_mutex == NULL) {
        return 0;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    size_t count = s_store.record_count;
    xSemaphoreGive(s_mutex);
    return count;
}

esp_err_t symptom_journal_get_pending(
    size_t index,
    symptom_journal_record_t *record)
{
    if (record == NULL || s_mutex == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    if (index >= s_store.record_count) {
        xSemaphoreGive(s_mutex);
        return ESP_ERR_NOT_FOUND;
    }
    *record = s_store.records[index];
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}

esp_err_t symptom_journal_acknowledge(uint32_t session_id)
{
    if (s_mutex == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_mutex, portMAX_DELAY);
    journal_store_t updated = s_store;
    size_t found = updated.record_count;
    for (size_t i = 0; i < updated.record_count; i++) {
        if (updated.records[i].session_id == session_id) {
            found = i;
            break;
        }
    }
    if (found == updated.record_count) {
        xSemaphoreGive(s_mutex);
        return ESP_ERR_NOT_FOUND;
    }

    for (size_t i = found + 1; i < updated.record_count; i++) {
        updated.records[i - 1] = updated.records[i];
    }
    updated.record_count--;
    memset(&updated.records[updated.record_count], 0,
           sizeof(updated.records[updated.record_count]));
    if (updated.latest_session_id == session_id) {
        updated.latest_synced = 1;
    }

    esp_err_t err = persist_store(&updated);
    if (err == ESP_OK) {
        s_store = updated;
    }
    xSemaphoreGive(s_mutex);
    return err;
}

symptom_journal_sync_state_t symptom_journal_latest_state(uint32_t *session_id)
{
    if (s_mutex == NULL) {
        return SYMPTOM_JOURNAL_SYNC_NONE;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    uint32_t latest_id = s_store.latest_session_id;
    bool synced = s_store.latest_synced != 0;
    bool pending = false;
    for (size_t i = 0; i < s_store.record_count; i++) {
        if (s_store.records[i].session_id == latest_id) {
            pending = true;
            break;
        }
    }
    if (session_id != NULL) {
        *session_id = latest_id;
    }
    xSemaphoreGive(s_mutex);

    if (latest_id == 0) {
        return SYMPTOM_JOURNAL_SYNC_NONE;
    }
    return pending || !synced
        ? SYMPTOM_JOURNAL_SYNC_PENDING
        : SYMPTOM_JOURNAL_SYNCED;
}
