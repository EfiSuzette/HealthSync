#include "sos_audio.h"
#include "voice_input.h"

#include "bsp/esp32_s3_touch_amoled_1_8.h"
#include "esp_codec_dev.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

#include <stdint.h>
#include <string.h>

#define SOS_AUDIO_SAMPLE_RATE_HZ 22050
#define SOS_AUDIO_FRAME_SAMPLES  441  // 20 ms at 22.05 kHz
#define SOS_AUDIO_VOLUME         70
#define SOS_AUDIO_TONE_HZ        1000
#define SOS_AUDIO_AMPLITUDE      7000
#define SOS_AUDIO_TONE_FRAMES    10   // 200 ms beep
#define SOS_AUDIO_PAUSE_FRAMES   15   // 300 ms silence

static const char *TAG = "SOS_AUDIO";
static esp_codec_dev_handle_t g_speaker = NULL;
static TaskHandle_t g_audio_task = NULL;
static SemaphoreHandle_t g_codec_owner = NULL;
static portMUX_TYPE g_request_lock = portMUX_INITIALIZER_UNLOCKED;
static bool g_sos_requested;
static int16_t g_audio_frame[SOS_AUDIO_FRAME_SAMPLES];

static bool try_claim_sos_codec(void)
{
    return g_codec_owner != NULL &&
        xSemaphoreTake(g_codec_owner, 0) == pdTRUE;
}

static void prepare_tone_frame(void)
{
    uint32_t phase = 0;

    // A simple square wave makes a clear alert beep without storing audio files.
    for (size_t i = 0; i < SOS_AUDIO_FRAME_SAMPLES; i++) {
        g_audio_frame[i] = (phase < SOS_AUDIO_SAMPLE_RATE_HZ / 2)
            ? SOS_AUDIO_AMPLITUDE
            : -SOS_AUDIO_AMPLITUDE;
        phase += SOS_AUDIO_TONE_HZ;
        if (phase >= SOS_AUDIO_SAMPLE_RATE_HZ) {
            phase -= SOS_AUDIO_SAMPLE_RATE_HZ;
        }
    }
}

static bool open_speaker(void)
{
    esp_codec_dev_sample_info_t format = {
        .sample_rate = SOS_AUDIO_SAMPLE_RATE_HZ,
        .channel = 1,
        .channel_mask = 0,
        .bits_per_sample = 16,
        .mclk_multiple = 0,
    };

    if (esp_codec_dev_open(g_speaker, &format) != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "Could not open speaker output");
        // Roll back partial codec/I2S enablement before handing ownership back.
        esp_codec_dev_close(g_speaker);
        return false;
    }

    if (esp_codec_dev_set_out_vol(g_speaker, SOS_AUDIO_VOLUME) !=
        ESP_CODEC_DEV_OK) {
        ESP_LOGW(TAG, "Could not set SOS speaker volume");
    }

    return true;
}

static void sos_audio_task(void *arg)
{
    (void)arg;
    bool active = false;
    bool speaker_open = false;
    uint32_t frame_index = 0;

    while (1) {
        uint32_t command = 0;

        if (!active) {
            // Sleep until the SOS manager reports an active alert.
            if (xTaskNotifyWait(0, UINT32_MAX, &command, portMAX_DELAY) == pdTRUE) {
                active = (command != 0);
            }

            if (!active) {
                continue;
            }

            // Stop microphone capture before SOS takes the shared ES8311/I2S codec.
            voice_input_cancel();
            while (!try_claim_sos_codec()) {
                vTaskDelay(pdMS_TO_TICKS(20));
                if (xTaskNotifyWait(0, UINT32_MAX, &command, 0) == pdTRUE &&
                    command == 0) {
                    active = false;
                }
                if (!active) {
                    break;
                }
            }
            if (!active) {
                continue;
            }

            speaker_open = open_speaker();
            if (!speaker_open) {
                xSemaphoreGive(g_codec_owner);
                active = false;
                continue;
            }
            frame_index = 0;
        }

        // Check for stop/start updates every 20 ms so SOS cancellation is quick.
        if (xTaskNotifyWait(0, UINT32_MAX, &command, 0) == pdTRUE) {
            active = (command != 0);
        }

        if (active) {
            const uint32_t pattern_length =
                SOS_AUDIO_TONE_FRAMES + SOS_AUDIO_PAUSE_FRAMES;
            bool tone_on = (frame_index % pattern_length) < SOS_AUDIO_TONE_FRAMES;

            if (tone_on) {
                prepare_tone_frame();
            } else {
                memset(g_audio_frame, 0, sizeof(g_audio_frame));
            }

            if (esp_codec_dev_write(
                    g_speaker,
                    g_audio_frame,
                    sizeof(g_audio_frame)) != ESP_CODEC_DEV_OK) {
                ESP_LOGE(TAG, "SOS speaker write failed");
                active = false;
            } else {
                frame_index++;
            }
        }

        if (!active && speaker_open) {
            esp_codec_dev_close(g_speaker);
            speaker_open = false;
            xSemaphoreGive(g_codec_owner);
        }
    }
}

esp_err_t sos_audio_init(void)
{
    if (g_audio_task != NULL) {
        return ESP_OK;
    }

    // Keep codec ownership exclusive while the SOS speaker is active.
    g_codec_owner = xSemaphoreCreateBinary();
    if (g_codec_owner == NULL) {
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreGive(g_codec_owner);

    // The board's ES8311 codec drives its built-in speaker through I2S.
    g_speaker = bsp_audio_codec_speaker_init();
    if (g_speaker == NULL) {
        ESP_LOGE(TAG, "Speaker codec initialization failed");
        return ESP_FAIL;
    }

    prepare_tone_frame();

    if (xTaskCreate(
            sos_audio_task,
            "sos_audio",
            3072,
            NULL,
            3,
            &g_audio_task) != pdPASS) {
        g_audio_task = NULL;
        return ESP_ERR_NO_MEM;
    }

    return ESP_OK;
}

void sos_audio_set_active(bool active)
{
    // Publish the request before notifying the audio task.
    portENTER_CRITICAL(&g_request_lock);
    g_sos_requested = active;
    portEXIT_CRITICAL(&g_request_lock);

    if (g_audio_task != NULL) {
        xTaskNotify(
            g_audio_task,
            active ? 1U : 0U,
            eSetValueWithOverwrite);
    }
}

bool sos_audio_is_requested(void)
{
    bool requested;
    portENTER_CRITICAL(&g_request_lock);
    requested = g_sos_requested;
    portEXIT_CRITICAL(&g_request_lock);
    return requested;
}

bool sos_audio_try_acquire_voice(void)
{
    if (g_codec_owner == NULL || sos_audio_is_requested() ||
        xSemaphoreTake(g_codec_owner, 0) != pdTRUE) {
        return false;
    }

    // SOS may be requested while the semaphore is being acquired.
    if (sos_audio_is_requested()) {
        xSemaphoreGive(g_codec_owner);
        return false;
    }
    return true;
}

void sos_audio_release_voice(void)
{
    if (g_codec_owner != NULL) {
        xSemaphoreGive(g_codec_owner);
    }
}
