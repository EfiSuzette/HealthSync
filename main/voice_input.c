#include "voice_input.h"

#include "bsp/esp32_s3_touch_amoled_1_8.h"
#include "esp_afe_config.h"
#include "esp_afe_sr_iface.h"
#include "esp_afe_sr_models.h"
#include "esp_codec_dev.h"
#include "esp_log.h"
#include "esp_mn_iface.h"
#include "esp_mn_models.h"
#include "esp_mn_speech_commands.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "model_path.h"
#include "sensor_hub.h"
#include "sos_audio.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define VOICE_SAMPLE_RATE_HZ 16000
#define VOICE_COMMAND_TIMEOUT_MS 6000
#define VOICE_INIT_MIN_VISIBLE_MS 300
#define VOICE_VAD_CONFIRM_FRAMES 3
#define VOICE_VAD_TAIL_FRAMES 10
#define VOICE_MIC_GAIN_DB 24.0f
#define VOICE_FEED_TASK_PRIORITY tskIDLE_PRIORITY
#define VOICE_RECOGNITION_TASK_PRIORITY (tskIDLE_PRIORITY + 1)

#define EVENT_LISTENING       (1U << 0)
#define EVENT_MIC_ACTIVE      (1U << 1)
#define EVENT_RECOGNITION_ACTIVE (1U << 2)

static const char *TAG = "VOICE_INPUT";

static const esp_afe_sr_iface_t *s_afe;
static esp_afe_sr_data_t *s_afe_data;
static esp_mn_iface_t *s_multinet;
static model_iface_data_t *s_multinet_data;
static srmodel_list_t *s_models;
static esp_codec_dev_handle_t s_microphone;
static EventGroupHandle_t s_events;
static SemaphoreHandle_t s_session_mutex;
static TaskHandle_t s_feed_task;
static TaskHandle_t s_recognition_task;
static int16_t *s_feed_buffer;
static size_t s_feed_samples;
static size_t s_feed_channels;
static size_t s_mn_samples;
static uint32_t s_feed_drop_count;
static uint32_t s_max_inference_ms;
static bool s_commands_allocated;
static bool s_microphone_open;
static bool s_codec_lease_held;
static bool s_ready;
static bool s_screen_active;
static bool s_init_in_progress;
static portMUX_TYPE s_state_lock = portMUX_INITIALIZER_UNLOCKED;
static voice_input_state_t s_state = VOICE_INPUT_NOT_READY;
static char s_result[64];

static void set_state_locked(voice_input_state_t state, const char *result)
{
    s_state = state;
    if (result != NULL) {
        strlcpy(s_result, result, sizeof(s_result));
    } else if (state != VOICE_INPUT_RECOGNIZED) {
        s_result[0] = '\0';
    }
}

static void set_state(voice_input_state_t state, const char *result)
{
    portENTER_CRITICAL(&s_state_lock);
    set_state_locked(state, result);
    portEXIT_CRITICAL(&s_state_lock);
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
    strlcpy(buffer, s_result, buffer_size);
    portEXIT_CRITICAL(&s_state_lock);
}

static void release_microphone(void)
{
    if (s_session_mutex == NULL ||
        xSemaphoreTake(s_session_mutex, portMAX_DELAY) != pdTRUE) {
        return;
    }

    xEventGroupClearBits(s_events, EVENT_LISTENING);
    // The capture worker owns each read/feed call; wait for it before closing I2S.
    while ((xEventGroupGetBits(s_events) & EVENT_MIC_ACTIVE) != 0) {
        vTaskDelay(1);
    }

    if (s_microphone_open) {
        esp_codec_dev_close(s_microphone);
        s_microphone_open = false;
    }
    if (s_codec_lease_held) {
        sos_audio_release_voice();
        s_codec_lease_held = false;
    }
    xSemaphoreGive(s_session_mutex);
}

static void feed_task(void *arg)
{
    (void)arg;
    const size_t frame_bytes =
        s_feed_samples * s_feed_channels * sizeof(int16_t);

    for (;;) {
        EventBits_t bits = xEventGroupWaitBits(
            s_events, EVENT_LISTENING, pdFALSE, pdTRUE, portMAX_DELAY);
        if ((bits & EVENT_LISTENING) == 0) {
            continue;
        }

        xEventGroupSetBits(s_events, EVENT_MIC_ACTIVE);
        while ((xEventGroupGetBits(s_events) & EVENT_LISTENING) != 0) {
            int read_result = esp_codec_dev_read(
                s_microphone, s_feed_buffer, (int)frame_bytes);
            if (read_result != ESP_CODEC_DEV_OK) {
                ESP_LOGE(TAG, "Microphone read failed: %d", read_result);
                set_state(VOICE_INPUT_ERROR, "Microphone read failed.");
                xEventGroupClearBits(s_events, EVENT_LISTENING);
                break;
            }

            if ((xEventGroupGetBits(s_events) & EVENT_LISTENING) == 0) {
                break;
            }

            int feed_result = s_afe->feed(s_afe_data, s_feed_buffer);
            if (feed_result == 0) {
                // Count dropped live frames so buffer pressure is visible in logs.
                s_feed_drop_count++;
                if ((s_feed_drop_count % 10U) == 1U) {
                    ESP_LOGW(TAG, "AFE feed buffer full; drops=%lu",
                             (unsigned long)s_feed_drop_count);
                }
            } else if (feed_result != (int)frame_bytes) {
                ESP_LOGE(TAG, "AFE feed returned %d for %u-byte frame",
                         feed_result, (unsigned)frame_bytes);
                set_state(VOICE_INPUT_ERROR, "Audio feed failed.");
                xEventGroupClearBits(s_events, EVENT_LISTENING);
                break;
            }
        }
        xEventGroupClearBits(s_events, EVENT_MIC_ACTIVE);
    }
}

static bool process_multinet_frame(
    int16_t *samples,
    const afe_fetch_result_t *afe_frame,
    bool log_slow_frame)
{
    int64_t inference_start_us = esp_timer_get_time();
    esp_mn_state_t result_state = s_multinet->detect(s_multinet_data, samples);
    uint32_t inference_ms = (uint32_t)(
        (esp_timer_get_time() - inference_start_us) / 1000);
    if (inference_ms > s_max_inference_ms) {
        s_max_inference_ms = inference_ms;
    }

    if (log_slow_frame) {
        uint32_t frame_period_ms = (uint32_t)(
            s_feed_samples * 1000U / VOICE_SAMPLE_RATE_HZ);
        if (inference_ms >= frame_period_ms) {
            ESP_LOGW(TAG, "MultiNet inference=%lu ms, frame=%lu ms, AFE free=%u%%",
                     (unsigned long)inference_ms,
                     (unsigned long)frame_period_ms,
                     (unsigned)(afe_frame->ringbuff_free_pct * 100.0f));
        }
    }

    if ((xEventGroupGetBits(s_events) & EVENT_LISTENING) == 0) {
        return true;
    }
    if (result_state == ESP_MN_STATE_DETECTED) {
        esp_mn_results_t *results = s_multinet->get_results(s_multinet_data);
        if (results != NULL && results->num > 0) {
            // Log the top candidate to distinguish a wrong match from no match.
            unsigned int probability_milli =
                (unsigned int)(results->prob[0] * 1000.0f);
            ESP_LOGI(TAG, "MultiNet top candidate: id=%d probability=%u.%03u",
                     results->command_id[0], probability_milli / 1000U,
                     probability_milli % 1000U);
            // Keep command IDs aligned with the IDs registered at initialization.
            if (results->command_id[0] == 1) {
                set_state(VOICE_INPUT_RECOGNIZED, "Headache");
                ESP_LOGI(TAG, "Recognized command: headache");
            } else if (results->command_id[0] == 2) {
                set_state(VOICE_INPUT_RECOGNIZED, "Fever");
                ESP_LOGI(TAG, "Recognized command: fever");
            } else if (results->command_id[0] == 3) {
                set_state(VOICE_INPUT_RECOGNIZED, "Cough");
                ESP_LOGI(TAG, "Recognized command: cough");
            } else if (results->command_id[0] == 4) {
                set_state(VOICE_INPUT_RECOGNIZED, "Nausea");
                ESP_LOGI(TAG, "Recognized command: nausea");
            } else if (results->command_id[0] == 5) {
                set_state(VOICE_INPUT_RECOGNIZED, "Stomach ache");
                ESP_LOGI(TAG, "Recognized command: stomach ache");
            } else if (results->command_id[0] == 6) {
                set_state(VOICE_INPUT_RECOGNIZED, "Sore throat");
                ESP_LOGI(TAG, "Recognized command: sore throat");
            } else if (results->command_id[0] == 7) {
                set_state(VOICE_INPUT_RECOGNIZED, "Dizziness");
                ESP_LOGI(TAG, "Recognized command: dizzy");
            } else if (results->command_id[0] == 8) {
                set_state(VOICE_INPUT_RECOGNIZED, "Runny nose");
                ESP_LOGI(TAG, "Recognized command: runny nose");
            } else if (results->command_id[0] == 9) {
                set_state(VOICE_INPUT_RECOGNIZED, "Blocked nose");
                ESP_LOGI(TAG, "Recognized command: blocked nose");
            } else if (results->command_id[0] == 10) {
                set_state(VOICE_INPUT_RECOGNIZED, "Sneezing");
                ESP_LOGI(TAG, "Recognized command: sneezing");
            } else if (results->command_id[0] == 11) {
                set_state(VOICE_INPUT_RECOGNIZED, "Body ache");
                ESP_LOGI(TAG, "Recognized command: body ache");
            } else if (results->command_id[0] == 12) {
                set_state(VOICE_INPUT_RECOGNIZED, "Fatigue");
                ESP_LOGI(TAG, "Recognized command: fatigue");
            } else if (results->command_id[0] == 13) {
                set_state(VOICE_INPUT_RECOGNIZED, "Vomiting");
                ESP_LOGI(TAG, "Recognized command: vomiting");
            } else if (results->command_id[0] == 14) {
                set_state(VOICE_INPUT_RECOGNIZED, "Diarrhoea");
                ESP_LOGI(TAG, "Recognized command: diarrhoea");
            } else if (results->command_id[0] == 15) {
                set_state(VOICE_INPUT_RECOGNIZED, "Chest pain");
                ESP_LOGI(TAG, "Recognized command: chest pain");
            } else if (results->command_id[0] == 16) {
                set_state(VOICE_INPUT_RECOGNIZED, "Back pain");
                ESP_LOGI(TAG, "Recognized command: back pain");
            } else if (results->command_id[0] == 19) {
                set_state(VOICE_INPUT_RECOGNIZED, "Shortness of breath");
                ESP_LOGI(TAG, "Recognized command: shortness of breath");
            } else if (results->command_id[0] == 20) {
                set_state(VOICE_INPUT_RECOGNIZED, "Loss of appetite");
                ESP_LOGI(TAG, "Recognized command: loss of appetite");
            } else if (results->command_id[0] == 21) {
                set_state(VOICE_INPUT_RECOGNIZED, "Bloating");
                ESP_LOGI(TAG, "Recognized command: bloating");
            } else if (results->command_id[0] == 22) {
                set_state(VOICE_INPUT_RECOGNIZED, "Muscle pain");
                ESP_LOGI(TAG, "Recognized command: muscle pain");
            } else if (results->command_id[0] == 23) {
                set_state(VOICE_INPUT_RECOGNIZED, "Joint pain");
                ESP_LOGI(TAG, "Recognized command: joint pain");
            } else if (results->command_id[0] == 24) {
                set_state(VOICE_INPUT_RECOGNIZED, "Palpitations");
                ESP_LOGI(TAG, "Recognized command: palpitations");
            } else {
                set_state(VOICE_INPUT_NO_MATCH, "No command detected.");
            }
        } else {
            set_state(VOICE_INPUT_NO_MATCH, "No command detected.");
        }
        xEventGroupClearBits(s_events, EVENT_LISTENING);
        return true;
    }
    if (result_state == ESP_MN_STATE_TIMEOUT) {
        set_state(VOICE_INPUT_NO_MATCH, "No command detected.");
        xEventGroupClearBits(s_events, EVENT_LISTENING);
        return true;
    }
    return false;
}

static bool append_multinet_audio(
    const int16_t *samples,
    size_t sample_count,
    int16_t *pending,
    size_t *pending_samples,
    const afe_fetch_result_t *afe_frame,
    bool log_slow_frame)
{
    while (sample_count > 0) {
        size_t samples_to_copy = s_mn_samples - *pending_samples;
        if (samples_to_copy > sample_count) {
            samples_to_copy = sample_count;
        }
        memcpy(pending + *pending_samples, samples,
               samples_to_copy * sizeof(*samples));
        *pending_samples += samples_to_copy;
        samples += samples_to_copy;
        sample_count -= samples_to_copy;

        if (*pending_samples == s_mn_samples) {
            *pending_samples = 0;
            if (process_multinet_frame(pending, afe_frame, log_slow_frame)) {
                return true;
            }
        }
    }
    return false;
}

static bool append_vad_preroll(
    int16_t **buffer,
    size_t *buffer_samples,
    size_t *buffer_capacity,
    const int16_t *samples,
    size_t sample_count)
{
    if (sample_count == 0) {
        return true;
    }
    if (samples == NULL || sample_count > SIZE_MAX - *buffer_samples) {
        return false;
    }

    size_t required_samples = *buffer_samples + sample_count;
    if (required_samples > *buffer_capacity) {
        if (required_samples > SIZE_MAX / sizeof(**buffer)) {
            return false;
        }
        int16_t *resized = realloc(
            *buffer, required_samples * sizeof(**buffer));
        if (resized == NULL) {
            return false;
        }
        *buffer = resized;
        *buffer_capacity = required_samples;
    }

    memcpy(*buffer + *buffer_samples, samples,
           sample_count * sizeof(*samples));
    *buffer_samples = required_samples;
    return true;
}

static void recognition_task(void *arg)
{
    (void)arg;

    for (;;) {
        EventBits_t bits = xEventGroupWaitBits(
            s_events, EVENT_LISTENING, pdFALSE, pdTRUE, portMAX_DELAY);
        if ((bits & EVENT_LISTENING) == 0) {
            continue;
        }

        xEventGroupSetBits(s_events, EVENT_RECOGNITION_ACTIVE);
        TickType_t session_started = xTaskGetTickCount();
        bool speech_started = false;
        uint8_t vad_speech_frames = 0;
        uint8_t vad_silence_tail_frames = 0;
        unsigned int min_afe_free_pct = 100;
        int16_t *mn_pending = malloc(s_mn_samples * sizeof(*mn_pending));
        size_t mn_pending_samples = 0;
        int16_t *vad_preroll = NULL;
        size_t vad_preroll_samples = 0;
        size_t vad_preroll_capacity = 0;
        if (mn_pending == NULL) {
            ESP_LOGE(TAG, "Could not allocate MultiNet audio staging buffer");
            set_state(VOICE_INPUT_ERROR, "Audio processing failed.");
            xEventGroupClearBits(s_events, EVENT_LISTENING);
        }
        while ((xEventGroupGetBits(s_events) & EVENT_LISTENING) != 0) {
            if ((xTaskGetTickCount() - session_started) >=
                pdMS_TO_TICKS(VOICE_COMMAND_TIMEOUT_MS)) {
                set_state(VOICE_INPUT_NO_MATCH, "No command detected.");
                xEventGroupClearBits(s_events, EVENT_LISTENING);
                break;
            }

            afe_fetch_result_t *frame =
                s_afe->fetch_with_delay(s_afe_data, pdMS_TO_TICKS(100));
            if (frame == NULL) {
                continue;
            }
            if (frame->ret_value == ESP_FAIL) {
                ESP_LOGE(TAG, "AFE fetch failed");
                set_state(VOICE_INPUT_ERROR, "Audio processing failed.");
                xEventGroupClearBits(s_events, EVENT_LISTENING);
                break;
            }
            if (frame->data == NULL) {
                ESP_LOGE(TAG, "AFE returned an empty audio frame");
                set_state(VOICE_INPUT_ERROR, "Audio processing failed.");
                xEventGroupClearBits(s_events, EVENT_LISTENING);
                break;
            }
            if (frame->data_size <= 0 ||
                (frame->data_size % sizeof(int16_t)) != 0) {
                ESP_LOGE(TAG, "AFE returned an invalid audio frame size");
                set_state(VOICE_INPUT_ERROR, "Audio processing failed.");
                xEventGroupClearBits(s_events, EVENT_LISTENING);
                break;
            }
            // Keep the low-water mark so brief buffer pressure is not hidden.
            unsigned int afe_free_pct =
                (unsigned int)(frame->ringbuff_free_pct * 100.0f);
            if (afe_free_pct < min_afe_free_pct) {
                min_afe_free_pct = afe_free_pct;
            }
            if ((xEventGroupGetBits(s_events) & EVENT_LISTENING) == 0) {
                break;
            }

            if (!speech_started) {
                // Listen for speech immediately so a quick response is not clipped.
                if (frame->vad_state == VAD_SPEECH) {
                    size_t frame_samples =
                        (size_t)frame->data_size / sizeof(*frame->data);
                    if (vad_speech_frames == 0) {
                        // Preserve AFE's transition cache before the first speech frame.
                        vad_preroll_samples = 0;
                        size_t cache_samples = frame->vad_cache_size > 0
                            ? (size_t)frame->vad_cache_size / sizeof(int16_t)
                            : 0;
                        if (frame->vad_cache != NULL && cache_samples > 0 &&
                            !append_vad_preroll(
                                &vad_preroll, &vad_preroll_samples,
                                &vad_preroll_capacity, frame->vad_cache,
                                cache_samples)) {
                            ESP_LOGE(TAG, "Could not buffer VAD cache");
                            set_state(
                                VOICE_INPUT_ERROR,
                                "Audio processing failed.");
                            xEventGroupClearBits(s_events, EVENT_LISTENING);
                            break;
                        }
                    }
                    if (!append_vad_preroll(
                            &vad_preroll, &vad_preroll_samples,
                            &vad_preroll_capacity, frame->data,
                            frame_samples)) {
                        ESP_LOGE(TAG, "Could not buffer VAD onset audio");
                        set_state(
                            VOICE_INPUT_ERROR, "Audio processing failed.");
                        xEventGroupClearBits(s_events, EVENT_LISTENING);
                        break;
                    }
                    if (vad_speech_frames < VOICE_VAD_CONFIRM_FRAMES) {
                        vad_speech_frames++;
                    }
                } else {
                    vad_speech_frames = 0;
                    vad_preroll_samples = 0;
                }
                if (vad_speech_frames < VOICE_VAD_CONFIRM_FRAMES) {
                    continue;
                }

                speech_started = true;
                s_multinet->clean(s_multinet_data);
                ESP_LOGI(TAG, "Speech detected; command recognition started");

                // Replay the cache and confirmed onset frames in original order.
                if (append_multinet_audio(
                        vad_preroll, vad_preroll_samples, mn_pending,
                        &mn_pending_samples, frame, false)) {
                    break;
                }
                if ((xEventGroupGetBits(s_events) & EVENT_LISTENING) == 0) {
                    break;
                }
                vad_preroll_samples = 0;
                continue;
            }

            if (frame->vad_state == VAD_SPEECH) {
                vad_silence_tail_frames = 0;
            } else if (vad_silence_tail_frames < VOICE_VAD_TAIL_FRAMES) {
                // Keep a short silence tail for MultiNet's final word frames.
                vad_silence_tail_frames++;
            } else {
                continue;
            }

            size_t frame_samples =
                (size_t)frame->data_size / sizeof(*frame->data);
            if (append_multinet_audio(
                    frame->data, frame_samples, mn_pending,
                    &mn_pending_samples, frame, true)) {
                break;
            }
        }

        free(mn_pending);
        free(vad_preroll);
        release_microphone();
        // Resume PPG and temperature polling when this capture session ends.
        sensor_hub_set_voice_listening(false);
        xEventGroupClearBits(s_events, EVENT_RECOGNITION_ACTIVE);
        ESP_LOGI(TAG, "Session ended; max inference=%lu ms, feed drops=%lu, AFE min free=%u%%",
                 (unsigned long)s_max_inference_ms,
                 (unsigned long)s_feed_drop_count, min_afe_free_pct);
    }
}

static void destroy_resources(void)
{
    if (s_events != NULL) {
        xEventGroupClearBits(s_events, EVENT_LISTENING);
        while ((xEventGroupGetBits(s_events) &
                (EVENT_MIC_ACTIVE | EVENT_RECOGNITION_ACTIVE)) != 0) {
            vTaskDelay(1);
        }
    }

    if (s_microphone_open && s_microphone != NULL) {
        esp_codec_dev_close(s_microphone);
        s_microphone_open = false;
    }
    if (s_codec_lease_held) {
        sos_audio_release_voice();
        s_codec_lease_held = false;
    }
    if (s_feed_task != NULL) {
        vTaskDelete(s_feed_task);
        s_feed_task = NULL;
    }
    if (s_recognition_task != NULL) {
        vTaskDelete(s_recognition_task);
        s_recognition_task = NULL;
    }
    if (s_commands_allocated) {
        esp_mn_commands_free();
        s_commands_allocated = false;
    }
    if (s_multinet_data != NULL && s_multinet != NULL) {
        s_multinet->destroy(s_multinet_data);
        s_multinet_data = NULL;
    }
    s_multinet = NULL;
    if (s_afe_data != NULL && s_afe != NULL) {
        s_afe->destroy(s_afe_data);
        s_afe_data = NULL;
    }
    s_afe = NULL;
    if (s_models != NULL) {
        esp_srmodel_deinit(s_models);
        s_models = NULL;
    }
    free(s_feed_buffer);
    s_feed_buffer = NULL;
    s_feed_samples = 0;
    s_feed_channels = 0;
    s_mn_samples = 0;
    if (s_microphone != NULL) {
        esp_codec_dev_delete(s_microphone);
        s_microphone = NULL;
    }
    if (s_events != NULL) {
        vEventGroupDelete(s_events);
        s_events = NULL;
    }
    if (s_session_mutex != NULL) {
        vSemaphoreDelete(s_session_mutex);
        s_session_mutex = NULL;
    }
    s_ready = false;
}

static esp_err_t initialize_resources(void)
{
    esp_err_t err = ESP_FAIL;
    s_events = xEventGroupCreate();
    s_session_mutex = xSemaphoreCreateMutex();
    if (s_events == NULL || s_session_mutex == NULL) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }

    s_microphone = bsp_audio_codec_microphone_init();
    if (s_microphone == NULL) {
        ESP_LOGE(TAG, "Could not create microphone codec handle");
        goto fail;
    }

    s_models = esp_srmodel_init("model");
    if (s_models == NULL) {
        ESP_LOGE(TAG, "Could not load speech models from model partition");
        goto fail;
    }

    char *mn_model = esp_srmodel_filter(
        s_models, ESP_MN_PREFIX, ESP_MN_ENGLISH);
    if (mn_model == NULL) {
        ESP_LOGE(TAG, "English MultiNet model is unavailable");
        goto fail;
    }
    s_multinet = esp_mn_handle_from_name(mn_model);
    if (s_multinet == NULL) {
        ESP_LOGE(TAG, "Could not get MultiNet model interface");
        goto fail;
    }
    s_multinet_data = s_multinet->create(
        mn_model, VOICE_COMMAND_TIMEOUT_MS);
    if (s_multinet_data == NULL) {
        ESP_LOGE(TAG, "Could not initialize MultiNet model");
        goto fail;
    }

    if (esp_mn_commands_alloc(s_multinet, s_multinet_data) != ESP_OK) {
        ESP_LOGE(TAG, "Could not allocate MultiNet command list");
        goto fail;
    }
    s_commands_allocated = true;
    // Stable IDs map alternate phrasings to one canonical symptom label.
    if (esp_mn_commands_add(1, "headache") != ESP_OK ||
        esp_mn_commands_add(1, "my head hurts") != ESP_OK ||
        esp_mn_commands_add(2, "fever") != ESP_OK ||
        esp_mn_commands_add(2, "I feel feverish") != ESP_OK ||
        esp_mn_commands_add(3, "cough") != ESP_OK ||
        esp_mn_commands_add(4, "nausea") != ESP_OK ||
        esp_mn_commands_add(4, "I feel like throwing up") != ESP_OK ||
        esp_mn_commands_add(5, "stomach ache") != ESP_OK ||
        esp_mn_commands_add(5, "my tummy hurts") != ESP_OK ||
        esp_mn_commands_add(6, "sore throat") != ESP_OK ||
        esp_mn_commands_add(6, "my throat hurts") != ESP_OK ||
        esp_mn_commands_add(7, "dizzy") != ESP_OK ||
        esp_mn_commands_add(7, "I feel dizzy") != ESP_OK ||
        esp_mn_commands_add(8, "runny nose") != ESP_OK ||
        esp_mn_commands_add(8, "my nose is running") != ESP_OK ||
        esp_mn_commands_add(9, "blocked nose") != ESP_OK ||
        esp_mn_commands_add(10, "sneezing") != ESP_OK ||
        esp_mn_commands_add(11, "body ache") != ESP_OK ||
        esp_mn_commands_add(11, "my body hurts") != ESP_OK ||
        esp_mn_commands_add(12, "fatigue") != ESP_OK ||
        esp_mn_commands_add(12, "I feel tired") != ESP_OK ||
        esp_mn_commands_add(13, "vomiting") != ESP_OK ||
        esp_mn_commands_add(13, "I threw up") != ESP_OK ||
        esp_mn_commands_add(14, "diarrhoea") != ESP_OK ||
        esp_mn_commands_add(15, "chest pain") != ESP_OK ||
        esp_mn_commands_add(16, "back pain") != ESP_OK ||
        esp_mn_commands_add(19, "shortness of breath") != ESP_OK ||
        esp_mn_commands_add(19, "it feels hard to breathe") != ESP_OK ||
        esp_mn_commands_add(20, "loss of appetite") != ESP_OK ||
        esp_mn_commands_add(21, "bloating") != ESP_OK ||
        esp_mn_commands_add(22, "muscle pain") != ESP_OK ||
        esp_mn_commands_add(22, "my muscles hurt") != ESP_OK ||
        esp_mn_commands_add(23, "joint pain") != ESP_OK ||
        esp_mn_commands_add(24, "palpitations") != ESP_OK ||
        esp_mn_commands_add(24, "my heart is racing") != ESP_OK) {
        ESP_LOGE(TAG, "Could not register Voice Symptoms commands");
        goto fail;
    }
    esp_mn_error_t *command_errors = esp_mn_commands_update();
    if (command_errors != NULL && command_errors->num > 0) {
        ESP_LOGE(TAG, "MultiNet rejected %d command(s)",
                 command_errors->num);
        goto fail;
    }

    afe_config_t *config = afe_config_init(
        "M", s_models, AFE_TYPE_SR, AFE_MODE_LOW_COST);
    if (config == NULL) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }
    // Tap-to-talk starts command detection directly; no WakeNet phrase is used.
    config->aec_init = false;
    config->se_init = false;
    config->ns_init = false;
    config->vad_init = true;
    config->vad_mode = VAD_MODE_2;
    config->wakenet_init = false;
    config->agc_init = false;
    config->memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;
    s_afe = esp_afe_handle_from_config(config);
    if (s_afe != NULL) {
        s_afe_data = s_afe->create_from_config(config);
    }
    afe_config_free(config);
    if (s_afe == NULL || s_afe_data == NULL) {
        ESP_LOGE(TAG, "Could not initialize AFE");
        goto fail;
    }
    s_afe->print_pipeline(s_afe_data);
    s_multinet->print_active_speech_commands(s_multinet_data);

    s_feed_samples = (size_t)s_afe->get_feed_chunksize(s_afe_data);
    s_feed_channels = (size_t)s_afe->get_feed_channel_num(s_afe_data);
    int afe_fetch_samples = s_afe->get_fetch_chunksize(s_afe_data);
    int mn_samples = s_multinet->get_samp_chunksize(s_multinet_data);
    if (s_feed_samples == 0 || s_feed_channels != 1 ||
        s_afe->get_samp_rate(s_afe_data) != VOICE_SAMPLE_RATE_HZ ||
        afe_fetch_samples <= 0 || mn_samples != afe_fetch_samples) {
        ESP_LOGE(TAG, "AFE and MultiNet audio frame formats do not match");
        err = ESP_ERR_INVALID_SIZE;
        goto fail;
    }
    s_mn_samples = (size_t)mn_samples;

    s_feed_buffer = malloc(s_feed_samples * s_feed_channels * sizeof(int16_t));
    if (s_feed_buffer == NULL) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }

    if (xTaskCreatePinnedToCore(
            feed_task, "voice_feed", 4096, NULL,
            VOICE_FEED_TASK_PRIORITY, &s_feed_task, 0) != pdPASS) {
        err = ESP_ERR_NO_MEM;
        goto fail;
    }
    if (xTaskCreatePinnedToCore(
            recognition_task, "voice_rec", 8192, NULL,
            VOICE_RECOGNITION_TASK_PRIORITY, &s_recognition_task, 1) != pdPASS) {
        vTaskDelete(s_feed_task);
        s_feed_task = NULL;
        err = ESP_ERR_NO_MEM;
        goto fail;
    }

    ESP_LOGI(TAG, "Ready for tap-to-talk symptom recognition (22 symptoms)");
    return ESP_OK;

fail:
    destroy_resources();
    return err;
}

static void initialization_task(void *arg)
{
    (void)arg;
    for (;;) {
        TickType_t init_started = xTaskGetTickCount();
        esp_err_t err = initialize_resources();
        // Leave time for the UI task to render the initializing message.
        TickType_t visible_ticks = pdMS_TO_TICKS(VOICE_INIT_MIN_VISIBLE_MS);
        TickType_t elapsed_ticks = xTaskGetTickCount() - init_started;
        if (elapsed_ticks < visible_ticks) {
            vTaskDelay(visible_ticks - elapsed_ticks);
        }

        portENTER_CRITICAL(&s_state_lock);
        bool active = s_screen_active;
        if (err == ESP_OK && active) {
            s_ready = true;
            s_init_in_progress = false;
            set_state_locked(VOICE_INPUT_READY, NULL);
            portEXIT_CRITICAL(&s_state_lock);
            break;
        }
        portEXIT_CRITICAL(&s_state_lock);

        if (err == ESP_OK) {
            // VS closed while setup was running; release models and workers now.
            destroy_resources();
        }

        portENTER_CRITICAL(&s_state_lock);
        active = s_screen_active;
        if (active && err == ESP_OK) {
            portEXIT_CRITICAL(&s_state_lock);
            continue;
        }
        s_init_in_progress = false;
        set_state_locked(active ? VOICE_INPUT_ERROR : VOICE_INPUT_NOT_READY,
                         active ? "Voice input unavailable. Try again." : NULL);
        portEXIT_CRITICAL(&s_state_lock);
        if (active && err != ESP_OK) {
            ESP_LOGE(TAG, "VS initialization failed: %s", esp_err_to_name(err));
        }
        break;
    }
    vTaskDelete(NULL);
}

esp_err_t voice_input_enter(void)
{
    portENTER_CRITICAL(&s_state_lock);
    s_screen_active = true;
    if (s_ready) {
        set_state_locked(VOICE_INPUT_READY, NULL);
        portEXIT_CRITICAL(&s_state_lock);
        return ESP_OK;
    }
    if (s_init_in_progress) {
        set_state_locked(VOICE_INPUT_INITIALIZING, NULL);
        portEXIT_CRITICAL(&s_state_lock);
        return ESP_OK;
    }
    s_init_in_progress = true;
    set_state_locked(VOICE_INPUT_INITIALIZING, NULL);
    portEXIT_CRITICAL(&s_state_lock);

    if (xTaskCreate(initialization_task, "voice_init", 8192, NULL,
                    tskIDLE_PRIORITY + 2, NULL) != pdPASS) {
        portENTER_CRITICAL(&s_state_lock);
        s_init_in_progress = false;
        set_state_locked(VOICE_INPUT_ERROR, "Voice input unavailable.");
        portEXIT_CRITICAL(&s_state_lock);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void voice_input_leave(void)
{
    portENTER_CRITICAL(&s_state_lock);
    s_screen_active = false;
    bool initializing = s_init_in_progress;
    bool ready = s_ready;
    if (!initializing) {
        s_ready = false;
        set_state_locked(VOICE_INPUT_NOT_READY, NULL);
    }
    portEXIT_CRITICAL(&s_state_lock);

    if (!initializing && ready) {
        voice_input_cancel();
        destroy_resources();
    }
}

void voice_input_request_cancel(void)
{
    // Signal workers immediately; resource teardown runs after LVGL returns.
    sensor_hub_set_voice_listening(false);
    if (s_events != NULL) {
        xEventGroupClearBits(s_events, EVENT_LISTENING);
    }
}

esp_err_t voice_input_start(void)
{
    if (!s_ready || s_events == NULL || s_session_mutex == NULL) {
        set_state(VOICE_INPUT_ERROR, "Voice input unavailable.");
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_session_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_INVALID_STATE;
    }

    EventBits_t active_bits = xEventGroupGetBits(s_events) &
        (EVENT_MIC_ACTIVE | EVENT_RECOGNITION_ACTIVE);
    if (active_bits != 0 ||
        voice_input_get_state() == VOICE_INPUT_LISTENING) {
        xSemaphoreGive(s_session_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    if (!sos_audio_try_acquire_voice()) {
        set_state(VOICE_INPUT_ERROR, "Audio is busy. Try again shortly.");
        xSemaphoreGive(s_session_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    s_codec_lease_held = true;

    esp_codec_dev_sample_info_t format = {
        .sample_rate = VOICE_SAMPLE_RATE_HZ,
        .channel = 1,
        .channel_mask = 0,
        .bits_per_sample = 16,
        .mclk_multiple = 0,
    };
    if (esp_codec_dev_open(s_microphone, &format) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "Could not open microphone at 16 kHz");
        esp_codec_dev_close(s_microphone);
        sos_audio_release_voice();
        s_codec_lease_held = false;
        set_state(VOICE_INPUT_ERROR, "Could not open microphone.");
        xSemaphoreGive(s_session_mutex);
        return ESP_FAIL;
    }
    s_microphone_open = true;
    if (esp_codec_dev_set_in_gain(s_microphone, VOICE_MIC_GAIN_DB) !=
        ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "Could not set microphone input gain");
    }
    if (s_afe->reset_buffer(s_afe_data) != 1) {
        esp_codec_dev_close(s_microphone);
        s_microphone_open = false;
        sos_audio_release_voice();
        s_codec_lease_held = false;
        set_state(VOICE_INPUT_ERROR, "Could not reset audio buffer.");
        xSemaphoreGive(s_session_mutex);
        return ESP_FAIL;
    }

    s_multinet->clean(s_multinet_data);
    s_feed_drop_count = 0;
    s_max_inference_ms = 0;
    sensor_hub_set_voice_listening(true);
    set_state(VOICE_INPUT_LISTENING,
              "Listening... say headache, fever, or cough.");
    xEventGroupSetBits(s_events, EVENT_LISTENING);
    xSemaphoreGive(s_session_mutex);
    ESP_LOGI(TAG, "Tap-to-talk session started");
    return ESP_OK;
}

void voice_input_cancel(void)
{
    sensor_hub_set_voice_listening(false);
    if (s_events == NULL || s_session_mutex == NULL) {
        return;
    }

    if (voice_input_get_state() == VOICE_INPUT_LISTENING) {
        set_state(VOICE_INPUT_READY, NULL);
    }
    release_microphone();
}
