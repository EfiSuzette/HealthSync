#include "voice_input.h"
#include "voice_commands.h"
#include "symptom_journal.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

#include "bsp/esp32_s3_touch_amoled_1_8.h"
#include "driver/i2s_std.h"
#include "esp_codec_dev.h"
#include "esp_log.h"
#include "esp_mn_iface.h"
#include "esp_mn_models.h"
#include "esp_mn_speech_commands.h"
#include "model_path.h"
#include "esp_afe_sr_iface.h"
#include "esp_afe_sr_models.h"
#include "esp_check.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "ble_telemetry.h"

#define VOICE_SAMPLE_RATE       16000
#define VOICE_COMMAND_TIMEOUT_MS 4000
#define VOICE_MIN_CONFIDENCE    0.50f

#define EVENT_LISTENING         (1U << 0)

static const char *TAG = "VOICE_INPUT";

static EventGroupHandle_t s_events;
static esp_codec_dev_handle_t s_microphone;
static srmodel_list_t *s_models;
static const esp_afe_sr_iface_t *s_afe;
static esp_afe_sr_data_t *s_afe_data;
static esp_mn_iface_t *s_multinet;
static model_iface_data_t *s_multinet_data;
static bool s_commands_initialized;
static bool s_ready;
static uint8_t s_symptom_ids[SYMPTOM_JOURNAL_MAX_SYMPTOMS];
static size_t s_symptom_count;
static uint64_t s_session_timestamp_ms;
static uint32_t s_session_id;

static int16_t *s_feed_buffer;
static size_t s_feed_samples;
static int s_feed_channels;

static portMUX_TYPE s_state_lock = portMUX_INITIALIZER_UNLOCKED;
static voice_input_state_t s_state = VOICE_INPUT_NOT_READY;
static char s_result[32];

static void set_state(voice_input_state_t state, const char *result)
{
    portENTER_CRITICAL(&s_state_lock);
    s_state = state;

    if (result != NULL) {
        snprintf(s_result, sizeof(s_result), "%s", result);
    } else if (state != VOICE_INPUT_RECOGNIZED) {
        s_result[0] = '\0';
    }

    portEXIT_CRITICAL(&s_state_lock);
}

static void finish_session(voice_input_state_t state, const char *result)
{
    if (s_events != NULL) {
        xEventGroupClearBits(s_events, EVENT_LISTENING);
    }
    set_state(state, result);
}

static void finish_journal_session(void)
{
    uint8_t symptom_ids[SYMPTOM_JOURNAL_MAX_SYMPTOMS];
    size_t symptom_count;
    uint64_t timestamp_ms;

    portENTER_CRITICAL(&s_state_lock);
    if (s_state == VOICE_INPUT_SESSION_SAVING ||
        s_state == VOICE_INPUT_SESSION_COMPLETE) {
        portEXIT_CRITICAL(&s_state_lock);
        return;
    }
    s_state = VOICE_INPUT_SESSION_SAVING;
    s_result[0] = '\0';
    symptom_count = s_symptom_count;
    memcpy(symptom_ids, s_symptom_ids, symptom_count);
    timestamp_ms = s_session_timestamp_ms;
    portEXIT_CRITICAL(&s_state_lock);

    if (s_events != NULL) {
        xEventGroupClearBits(s_events, EVENT_LISTENING);
    }

    if (symptom_count == 0) {
        portENTER_CRITICAL(&s_state_lock);
        s_session_id = 0;
        portEXIT_CRITICAL(&s_state_lock);
        set_state(VOICE_INPUT_SESSION_COMPLETE, "No symptoms recorded.");
        return;
    }

    uint32_t session_id = 0;
    esp_err_t err = symptom_journal_save_session(
        symptom_ids, symptom_count, timestamp_ms, &session_id);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not save symptom session: %s", esp_err_to_name(err));
        set_state(VOICE_INPUT_STORAGE_ERROR, "Could not save symptom session.");
        return;
    }

    portENTER_CRITICAL(&s_state_lock);
    s_session_id = session_id;
    portEXIT_CRITICAL(&s_state_lock);
    ble_telemetry_sync_symptom_journal();
    set_state(VOICE_INPUT_SESSION_COMPLETE, NULL);
}

static bool append_symptom(uint8_t command_id)
{
    bool added = false;
    portENTER_CRITICAL(&s_state_lock);
    bool already_present = false;
    for (size_t i = 0; i < s_symptom_count; i++) {
        if (s_symptom_ids[i] == command_id) {
            already_present = true;
            break;
        }
    }
    if (!already_present && s_symptom_count < SYMPTOM_JOURNAL_MAX_SYMPTOMS) {
        s_symptom_ids[s_symptom_count++] = command_id;
        added = true;
    }
    portEXIT_CRITICAL(&s_state_lock);
    return added || already_present;
}

static void release_partial_resources(void)
{
    if (s_commands_initialized) {
        esp_mn_commands_free();
        s_commands_initialized = false;
    }

    if (s_multinet_data != NULL && s_multinet != NULL) {
        s_multinet->destroy(s_multinet_data);
        s_multinet_data = NULL;
    }

    if (s_afe_data != NULL && s_afe != NULL) {
        s_afe->destroy(s_afe_data);
        s_afe_data = NULL;
    }

    if (s_models != NULL) {
        esp_srmodel_deinit(s_models);
        s_models = NULL;
    }

    if (s_microphone != NULL) {
        esp_codec_dev_close(s_microphone);
        esp_codec_dev_delete(s_microphone);
        s_microphone = NULL;
    }

    free(s_feed_buffer);
    s_feed_buffer = NULL;

    if (s_events != NULL) {
        vEventGroupDelete(s_events);
        s_events = NULL;
    }
}

static esp_err_t initialize_audio(void)
{
    i2s_std_config_t i2s_config = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(VOICE_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIP_SLOT_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_16BIT,
            I2S_SLOT_MODE_MONO
        ),
        .gpio_cfg = {
            .mclk = BSP_I2S_MCLK,
            .bclk = BSP_I2S_SCLK,
            .ws = BSP_I2S_LCLK,
            .dout = BSP_I2S_DOUT,
            .din = BSP_I2S_DSIN,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };

    ESP_RETURN_ON_ERROR(bsp_i2c_init(), TAG, "I2C initialization failed");
    ESP_RETURN_ON_ERROR(bsp_audio_init(&i2s_config), TAG, "I2S initialization failed");

    s_microphone = bsp_audio_codec_microphone_init();
    if (s_microphone == NULL) {
        ESP_LOGE(TAG, "Microphone codec initialization failed");
        return ESP_FAIL;
    }

    esp_codec_dev_sample_info_t format = {
        .sample_rate = VOICE_SAMPLE_RATE,
        .channel = 1,
        .channel_mask = 0,
        .bits_per_sample = 16,
        .mclk_multiple = 0,
    };

    if (esp_codec_dev_open(s_microphone, &format) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "Could not open microphone at 16 kHz");
        return ESP_FAIL;
    }

    return ESP_OK;
}

static esp_err_t initialize_models(void)
{
    s_models = esp_srmodel_init("model");
    if (s_models == NULL) {
        ESP_LOGE(TAG, "Could not load ESP-SR 'model' partition");
        return ESP_ERR_NOT_FOUND;
    }

    /* Configure the English MultiNet6 model in ESP-SR menuconfig. */
    char *mn_model = esp_srmodel_filter(s_models, ESP_MN_PREFIX, ESP_MN_ENGLISH);
    if (mn_model == NULL) {
        ESP_LOGE(TAG, "English MultiNet model is missing");
        return ESP_ERR_NOT_FOUND;
    }

    s_multinet = esp_mn_handle_from_name(mn_model);
    if (s_multinet == NULL) {
        ESP_LOGE(TAG, "Could not create MultiNet interface");
        return ESP_FAIL;
    }

    s_multinet_data = s_multinet->create(mn_model, VOICE_COMMAND_TIMEOUT_MS);
    if (s_multinet_data == NULL) {
        ESP_LOGE(TAG, "Could not initialize MultiNet");
        return ESP_FAIL;
    }

    if (esp_mn_commands_alloc(s_multinet, s_multinet_data) != ESP_OK) {
        ESP_LOGE(TAG, "Could not allocate command list");
        return ESP_FAIL;
    }
    s_commands_initialized = true;

    for (size_t i = 0; i < voice_command_count; i++) {
        if (esp_mn_commands_add(voice_commands[i].id,
                                voice_commands[i].spoken_phrase) != ESP_OK) {
            ESP_LOGE(TAG, "Could not add MultiNet command: %s",
                     voice_commands[i].spoken_phrase);
            return ESP_ERR_INVALID_ARG;
        }
    }

    esp_mn_error_t *command_errors = esp_mn_commands_update();
    if (command_errors != NULL && command_errors->num > 0) {
        ESP_LOGE(TAG, "MultiNet rejected %d command(s)", command_errors->num);
        return ESP_ERR_INVALID_ARG;
    }

    afe_config_t *config =
        afe_config_init("M", s_models, AFE_TYPE_SR, AFE_MODE_LOW_COST);
    if (config == NULL) {
        ESP_LOGE(TAG, "Could not create AFE configuration");
        return ESP_ERR_NO_MEM;
    }

    config->aec_init = false;
    config->ns_init = false;
    config->vad_init = false;
    config->wakenet_init = false;
    config->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;

    s_afe = esp_afe_handle_from_config(config);
    if (s_afe != NULL) {
        s_afe_data = s_afe->create_from_config(config);
    }
    afe_config_free(config);

    if (s_afe == NULL || s_afe_data == NULL) {
        ESP_LOGE(TAG, "Could not initialize AFE");
        return ESP_FAIL;
    }

    s_feed_samples = (size_t)s_afe->get_feed_chunksize(s_afe_data);
    s_feed_channels = s_afe->get_feed_channel_num(s_afe_data);

    int afe_fetch_samples = s_afe->get_fetch_chunksize(s_afe_data);
    int mn_samples = s_multinet->get_samp_chunksize(s_multinet_data);

    if (s_feed_samples == 0 || s_feed_channels != 1 ||
        afe_fetch_samples <= 0 || mn_samples != afe_fetch_samples) {
        ESP_LOGE(TAG, "AFE and MultiNet audio frame sizes do not match");
        return ESP_ERR_INVALID_SIZE;
    }

    s_feed_buffer = malloc(s_feed_samples * (size_t)s_feed_channels * sizeof(int16_t));
    if (s_feed_buffer == NULL) {
        return ESP_ERR_NO_MEM;
    }

    s_events = xEventGroupCreate();
    if (s_events == NULL) {
        return ESP_ERR_NO_MEM;
    }

    return ESP_OK;
}

static void microphone_task(void *arg)
{
    (void)arg;

    for (;;) {
        xEventGroupWaitBits(
            s_events, EVENT_LISTENING, pdFALSE, pdTRUE, portMAX_DELAY
        );

        if ((xEventGroupGetBits(s_events) & EVENT_LISTENING) == 0) {
            continue;
        }

        size_t bytes = s_feed_samples * (size_t)s_feed_channels * sizeof(int16_t);
        int read_result = esp_codec_dev_read(s_microphone, s_feed_buffer, (int)bytes);

        if (read_result != ESP_CODEC_DEV_OK) {
            ESP_LOGE(TAG, "Microphone read failed: %d", read_result);
            finish_session(VOICE_INPUT_ERROR, NULL);
            continue;
        }

        if ((xEventGroupGetBits(s_events) & EVENT_LISTENING) == 0) {
            continue;
        }

        int feed_result = s_afe->feed(s_afe_data, s_feed_buffer);

        if (feed_result != (int)bytes) {
            ESP_LOGE(TAG, "AFE feed failed: wrote %d of %u bytes",
                    feed_result, (unsigned)bytes);
            finish_session(VOICE_INPUT_ERROR, NULL);
        }
    }
}

static void recognition_task(void *arg)
{
    (void)arg;

    for (;;) {
        xEventGroupWaitBits(
            s_events, EVENT_LISTENING, pdFALSE, pdTRUE, portMAX_DELAY
        );

        if ((xEventGroupGetBits(s_events) & EVENT_LISTENING) == 0) {
            continue;
        }

        afe_fetch_result_t *frame =
            s_afe->fetch_with_delay(s_afe_data, pdMS_TO_TICKS(100));

        if (frame == NULL || frame->ret_value == ESP_FAIL) {
            continue;
        }

        if ((xEventGroupGetBits(s_events) & EVENT_LISTENING) == 0) {
            continue;
        }

        esp_mn_state_t result_state = s_multinet->detect(
            s_multinet_data, frame->data
        );

        if ((xEventGroupGetBits(s_events) & EVENT_LISTENING) == 0) {
            continue;
        }

        if (result_state == ESP_MN_STATE_DETECTED) {
            esp_mn_results_t *results =
                s_multinet->get_results(s_multinet_data);

            if (results == NULL || results->num <= 0) {
                s_multinet->clean(s_multinet_data);
                continue;
            }

            char *candidate =
                esp_mn_commands_get_string(results->command_id[0]);

            ESP_LOGI(TAG, "Candidate: id=%d text=%s confidence=%.2f",
                    results->command_id[0],
                    candidate != NULL ? candidate : "(unknown)",
                    results->prob[0]);

            const char *text = voice_command_text(results->command_id[0]);
            if (text == NULL || results->prob[0] < VOICE_MIN_CONFIDENCE) {
                s_multinet->clean(s_multinet_data);
            } else {
                ESP_LOGI(
                    TAG,
                    "Recognized %s (confidence %.2f)",
                    text,
                    results->prob[0]
                );

                if (strcmp(text, "Stop") == 0 || strcmp(text, "Done") == 0) {
                    finish_journal_session();
                } else if (results->command_id[0] > UINT8_MAX ||
                           !append_symptom((uint8_t)results->command_id[0])) {
                    set_state(VOICE_INPUT_STORAGE_ERROR,
                              "Symptom list is full. Say DONE to save it.");
                } else {
                    set_state(VOICE_INPUT_LISTENING_FOR_COMMAND, text);
                    s_multinet->clean(s_multinet_data);
                }
            }
        } else if (result_state == ESP_MN_STATE_TIMEOUT) {
            s_multinet->clean(s_multinet_data);
        }
    }
}

esp_err_t voice_input_init(void)
{
    if (s_ready) {
        return ESP_OK;
    }

    esp_err_t err = symptom_journal_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not initialize symptom journal: %s",
                 esp_err_to_name(err));
        set_state(VOICE_INPUT_ERROR, NULL);
        return err;
    }

    err = initialize_audio();
    if (err != ESP_OK) {
        goto fail;
    }

    err = initialize_models();
    if (err != ESP_OK) {
        goto fail;
    }

    if (xTaskCreate(microphone_task, "voice_mic", 4096, NULL, 3, NULL) != pdPASS) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }

    if (xTaskCreate(recognition_task, "voice_rec", 6144, NULL, 3, NULL) != pdPASS) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }

    s_ready = true;
    set_state(VOICE_INPUT_IDLE, NULL);
    ESP_LOGI(TAG, "Voice input initialized");
    return ESP_OK;

fail:
    release_partial_resources();
    set_state(VOICE_INPUT_ERROR, NULL);
    return err;
}

esp_err_t voice_input_start(void)
{
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    voice_input_state_t state = voice_input_get_state();
    if (state == VOICE_INPUT_LISTENING_FOR_WAKE_WORD ||
        state == VOICE_INPUT_LISTENING_FOR_COMMAND ||
        state == VOICE_INPUT_SESSION_SAVING) {
        return ESP_ERR_INVALID_STATE;
    }

    portENTER_CRITICAL(&s_state_lock);
    s_symptom_count = 0;
    s_session_id = 0;
    s_session_timestamp_ms = 0;
    memset(s_symptom_ids, 0, sizeof(s_symptom_ids));
    portEXIT_CRITICAL(&s_state_lock);

    uint64_t timestamp_ms = 0;
    struct timeval now;
    if (gettimeofday(&now, NULL) == 0 && now.tv_sec >= 1704067200) {
        timestamp_ms = (uint64_t)now.tv_sec * 1000ULL +
                       (uint64_t)now.tv_usec / 1000ULL;
    }
    portENTER_CRITICAL(&s_state_lock);
    s_session_timestamp_ms = timestamp_ms;
    portEXIT_CRITICAL(&s_state_lock);
    s_multinet->clean(s_multinet_data);

    if (s_afe->reset_buffer(s_afe_data) != 1) {
        set_state(VOICE_INPUT_ERROR, NULL);
        return ESP_FAIL;
    }

    set_state(VOICE_INPUT_LISTENING_FOR_COMMAND, NULL);
    xEventGroupSetBits(s_events, EVENT_LISTENING);
    return ESP_OK;
}

void voice_input_stop(void)
{
    if (!s_ready) {
        return;
    }
    finish_journal_session();
}

voice_input_state_t voice_input_get_state(void)
{
    voice_input_state_t state;

    portENTER_CRITICAL(&s_state_lock);
    state = s_state;
    portEXIT_CRITICAL(&s_state_lock);

    return state;
}

void voice_input_get_result(char *buffer, size_t buffer_size)
{
    if (buffer == NULL || buffer_size == 0) {
        return;
    }

    portENTER_CRITICAL(&s_state_lock);
    strncpy(buffer, s_result, buffer_size - 1);
    buffer[buffer_size - 1] = '\0';
    portEXIT_CRITICAL(&s_state_lock);
}

void voice_input_get_symptoms(char *buffer, size_t buffer_size)
{
    if (buffer == NULL || buffer_size == 0) {
        return;
    }

    uint8_t symptom_ids[SYMPTOM_JOURNAL_MAX_SYMPTOMS];
    size_t count;
    portENTER_CRITICAL(&s_state_lock);
    count = s_symptom_count;
    memcpy(symptom_ids, s_symptom_ids, count);
    portEXIT_CRITICAL(&s_state_lock);

    buffer[0] = '\0';
    size_t used = 0;
    for (size_t i = 0; i < count && used < buffer_size - 1; i++) {
        const char *text = voice_command_text(symptom_ids[i]);
        if (text == NULL) {
            continue;
        }
        int written = snprintf(buffer + used, buffer_size - used,
                               "%s%s", used == 0 ? "" : "\n", text);
        if (written < 0 || (size_t)written >= buffer_size - used) {
            buffer[buffer_size - 1] = '\0';
            return;
        }
        used += (size_t)written;
    }
}

uint32_t voice_input_get_session_id(void)
{
    uint32_t session_id;
    portENTER_CRITICAL(&s_state_lock);
    session_id = s_session_id;
    portEXIT_CRITICAL(&s_state_lock);
    return session_id;
}

bool voice_input_has_valid_timestamp(void)
{
    bool valid;
    portENTER_CRITICAL(&s_state_lock);
    valid = s_session_timestamp_ms != 0;
    portEXIT_CRITICAL(&s_state_lock);
    return valid;
}
