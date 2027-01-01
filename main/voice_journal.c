#include "voice_journal.h"

#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include <string.h>

static const char *TAG = "VOICE_JOURNAL";

#define JOURNAL_NAMESPACE "voicejournal"
#define JOURNAL_KEY "pending"
#define JOURNAL_MAGIC "VJ01"
#define JOURNAL_HEADER_SIZE 5
#define JOURNAL_RECORD_SIZE 32
#define JOURNAL_BLOB_SIZE \
    (JOURNAL_HEADER_SIZE + VOICE_JOURNAL_MAX_PENDING * JOURNAL_RECORD_SIZE)

static voice_journal_entry_t s_entries[VOICE_JOURNAL_MAX_PENDING];
static size_t s_entry_count;
static SemaphoreHandle_t s_mutex;
static bool s_initialized;

static void put_u64_le(uint8_t *dst, uint64_t value)
{
    for (size_t i = 0; i < 8; i++) {
        dst[i] = (uint8_t)(value >> (i * 8));
    }
}

static uint64_t get_u64_le(const uint8_t *src)
{
    uint64_t value = 0;
    for (size_t i = 0; i < 8; i++) {
        value |= (uint64_t)src[i] << (i * 8);
    }
    return value;
}

static void encode_entry(uint8_t *dst, const voice_journal_entry_t *entry)
{
    memcpy(dst, entry->entry_id, VOICE_JOURNAL_ID_SIZE);
    dst[16] = entry->catalog_version;
    put_u64_le(dst + 17, entry->recorded_at_ms);
    dst[25] = (uint8_t)entry->utc_offset_minutes;
    dst[26] = (uint8_t)((uint16_t)entry->utc_offset_minutes >> 8);
    dst[27] = entry->symptom_count;
    memcpy(dst + 28, entry->symptom_codes, VOICE_JOURNAL_MAX_SYMPTOMS);
}

static void decode_entry(voice_journal_entry_t *entry, const uint8_t *src)
{
    memcpy(entry->entry_id, src, VOICE_JOURNAL_ID_SIZE);
    entry->catalog_version = src[16];
    entry->recorded_at_ms = get_u64_le(src + 17);
    entry->utc_offset_minutes = (int16_t)(
        (uint16_t)src[25] | ((uint16_t)src[26] << 8));
    entry->symptom_count = src[27];
    memcpy(entry->symptom_codes, src + 28, VOICE_JOURNAL_MAX_SYMPTOMS);
}

static void encode_store(uint8_t blob[JOURNAL_BLOB_SIZE])
{
    memset(blob, 0, JOURNAL_BLOB_SIZE);
    memcpy(blob, JOURNAL_MAGIC, 4);
    blob[4] = (uint8_t)s_entry_count;
    for (size_t i = 0; i < s_entry_count; i++) {
        encode_entry(
            blob + JOURNAL_HEADER_SIZE + i * JOURNAL_RECORD_SIZE,
            &s_entries[i]);
    }
}

static esp_err_t persist_store(void)
{
    uint8_t blob[JOURNAL_BLOB_SIZE];
    encode_store(blob);

    nvs_handle_t handle;
    esp_err_t err = nvs_open(JOURNAL_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(handle, JOURNAL_KEY, blob, sizeof(blob));
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err;
}

esp_err_t voice_journal_init(void)
{
    if (s_initialized) {
        return ESP_OK;
    }
    s_mutex = xSemaphoreCreateMutex();
    if (s_mutex == NULL) {
        return ESP_ERR_NO_MEM;
    }

    nvs_handle_t handle;
    esp_err_t err = nvs_open(JOURNAL_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        s_entry_count = 0;
        memset(s_entries, 0, sizeof(s_entries));
        s_initialized = true;
        return ESP_OK;
    }
    if (err != ESP_OK) {
        vSemaphoreDelete(s_mutex);
        s_mutex = NULL;
        return err;
    }

    uint8_t blob[JOURNAL_BLOB_SIZE];
    size_t blob_size = sizeof(blob);
    err = nvs_get_blob(handle, JOURNAL_KEY, blob, &blob_size);
    nvs_close(handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        s_entry_count = 0;
        memset(s_entries, 0, sizeof(s_entries));
        s_initialized = true;
        return ESP_OK;
    }
    if (err != ESP_OK || blob_size != sizeof(blob) ||
        memcmp(blob, JOURNAL_MAGIC, 4) != 0 ||
        blob[4] > VOICE_JOURNAL_MAX_PENDING) {
        vSemaphoreDelete(s_mutex);
        s_mutex = NULL;
        ESP_LOGE(TAG, "Pending journal data is invalid");
        return err == ESP_OK ? ESP_ERR_INVALID_STATE : err;
    }

    s_entry_count = blob[4];
    memset(s_entries, 0, sizeof(s_entries));
    for (size_t i = 0; i < s_entry_count; i++) {
        decode_entry(
            &s_entries[i],
            blob + JOURNAL_HEADER_SIZE + i * JOURNAL_RECORD_SIZE);
        if (s_entries[i].catalog_version != VOICE_JOURNAL_CATALOG_VERSION ||
            s_entries[i].symptom_count == 0 ||
            s_entries[i].symptom_count > VOICE_JOURNAL_MAX_SYMPTOMS) {
            vSemaphoreDelete(s_mutex);
            s_mutex = NULL;
            ESP_LOGE(TAG, "Pending journal record is invalid");
            return ESP_ERR_INVALID_STATE;
        }
    }
    s_initialized = true;
    ESP_LOGI(TAG, "Loaded %u pending journal entries", (unsigned)s_entry_count);
    return ESP_OK;
}

esp_err_t voice_journal_save(
    const uint8_t *symptom_codes,
    size_t symptom_count,
    uint64_t recorded_at_ms,
    int16_t utc_offset_minutes,
    voice_journal_entry_t *saved_entry)
{
    if (!s_initialized || symptom_codes == NULL || saved_entry == NULL ||
        symptom_count == 0 || symptom_count > VOICE_JOURNAL_MAX_SYMPTOMS ||
        utc_offset_minutes < -840 || utc_offset_minutes > 840) {
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < symptom_count; i++) {
        if (symptom_codes[i] == 0 || symptom_codes[i] > 22) {
            return ESP_ERR_INVALID_ARG;
        }
        for (size_t j = 0; j < i; j++) {
            if (symptom_codes[i] == symptom_codes[j]) {
                return ESP_ERR_INVALID_ARG;
            }
        }
    }
    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (s_entry_count >= VOICE_JOURNAL_MAX_PENDING) {
        xSemaphoreGive(s_mutex);
        return ESP_ERR_NVS_NOT_ENOUGH_SPACE;
    }

    voice_journal_entry_t entry = {0};
    esp_fill_random(entry.entry_id, sizeof(entry.entry_id));
    entry.entry_id[6] = (entry.entry_id[6] & 0x0F) | 0x40;
    entry.entry_id[8] = (entry.entry_id[8] & 0x3F) | 0x80;
    entry.catalog_version = VOICE_JOURNAL_CATALOG_VERSION;
    entry.recorded_at_ms = recorded_at_ms;
    entry.utc_offset_minutes = utc_offset_minutes;
    entry.symptom_count = (uint8_t)symptom_count;
    memcpy(entry.symptom_codes, symptom_codes, symptom_count);

    s_entries[s_entry_count] = entry;
    s_entry_count++;
    esp_err_t err = persist_store();
    if (err != ESP_OK) {
        s_entry_count--;
        memset(&s_entries[s_entry_count], 0, sizeof(s_entries[s_entry_count]));
    } else {
        *saved_entry = entry;
    }
    xSemaphoreGive(s_mutex);
    return err;
}

esp_err_t voice_journal_get_oldest(voice_journal_entry_t *entry)
{
    if (!s_initialized || entry == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (s_entry_count == 0) {
        xSemaphoreGive(s_mutex);
        return ESP_ERR_NOT_FOUND;
    }
    *entry = s_entries[0];
    xSemaphoreGive(s_mutex);
    return ESP_OK;
}

esp_err_t voice_journal_acknowledge(
    const uint8_t entry_id[VOICE_JOURNAL_ID_SIZE])
{
    if (!s_initialized || entry_id == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    size_t index = 0;
    while (index < s_entry_count &&
           memcmp(s_entries[index].entry_id, entry_id,
                  VOICE_JOURNAL_ID_SIZE) != 0) {
        index++;
    }
    if (index == s_entry_count) {
        xSemaphoreGive(s_mutex);
        return ESP_OK; // Duplicate or stale ACKs are idempotent no-ops.
    }

    voice_journal_entry_t removed = s_entries[index];
    size_t old_count = s_entry_count;
    for (size_t i = index; i + 1 < s_entry_count; i++) {
        s_entries[i] = s_entries[i + 1];
    }
    s_entry_count--;
    memset(&s_entries[s_entry_count], 0, sizeof(s_entries[s_entry_count]));

    esp_err_t err = persist_store();
    if (err != ESP_OK) {
        for (size_t i = old_count - 1; i > index; i--) {
            s_entries[i] = s_entries[i - 1];
        }
        s_entries[index] = removed;
        s_entry_count = old_count;
    }
    xSemaphoreGive(s_mutex);
    return err;
}

size_t voice_journal_pending_count(void)
{
    if (!s_initialized || xSemaphoreTake(s_mutex, portMAX_DELAY) != pdTRUE) {
        return 0;
    }
    size_t count = s_entry_count;
    xSemaphoreGive(s_mutex);
    return count;
}
