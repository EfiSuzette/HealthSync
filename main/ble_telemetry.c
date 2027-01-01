#include "ble_telemetry.h"
#include "step_counter.h"
#include "sos_manager.h"
#include "voice_journal.h"
#include "esp_log.h"
#include "host/ble_att.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include <stdio.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/time.h>

#include "rtc_pcf85063.h"

static const char *TAG = "BLE_TELEMETRY";
#define DEVICE_NAME "HealthSync Watch"

// Preserved existing service UUID definition
static const ble_uuid128_t g_svc_uuid =
    BLE_UUID128_INIT(0x4f, 0xaf, 0xc2, 0x01, 0x1f, 0xb5, 0x45, 0x9e, 0x8f, 0xcc, 0xc5, 0xc9, 0xc3, 0x31, 0x91, 0x4b);

// Preserved existing sensor telemetry characteristic UUID definition
static const ble_uuid128_t g_sensor_char_uuid =
    BLE_UUID128_INIT(0xbe, 0xb5, 0x48, 0x3e, 0x36, 0xe1, 0x46, 0x88, 0xb7, 0xf5, 0xea, 0x07, 0x36, 0x1b, 0x26, 0xa8);

// Corrected Little-Endian initializer -> displays as 4fafc202-1fb5-459e-8fcc-c5c9c331914b in nRF Connect
static const ble_uuid128_t g_step_char_uuid =
    BLE_UUID128_INIT(0x4b, 0x91, 0x31, 0xc3, 0xc9, 0xc5, 0xcc, 0x8f, 0x9e, 0x45, 0xb5, 0x1f, 0x02, 0xc2, 0xaf, 0x4f);

static const ble_uuid128_t g_sos_char_uuid =
    BLE_UUID128_INIT(0x10, 0x6d, 0x3a, 0x92, 0x8b, 0x44, 0x4f, 0x21,
                     0xa7, 0x35, 0x62, 0x0c, 0xd9, 0x11, 0x5e, 0x80);

static const ble_uuid128_t g_time_sync_char_uuid =
    BLE_UUID128_INIT(0x01, 0x00, 0xb7, 0xc2,
                     0x40, 0x5a, 0x70, 0x8d,
                     0x92, 0x4b, 0x31, 0x6a,
                     0x01, 0x00, 0x0f, 0x8c);

// These canonical UUIDs are 4fafc203-... (transfer) and 4fafc204-... (ACK).
static const ble_uuid128_t g_journal_transfer_char_uuid =
    BLE_UUID128_INIT(0x4b, 0x91, 0x31, 0xc3, 0xc9, 0xc5, 0xcc, 0x8f,
                     0x9e, 0x45, 0xb5, 0x1f, 0x03, 0xc2, 0xaf, 0x4f);
static const ble_uuid128_t g_journal_ack_char_uuid =
    BLE_UUID128_INIT(0x4b, 0x91, 0x31, 0xc3, 0xc9, 0xc5, 0xcc, 0x8f,
                     0x9e, 0x45, 0xb5, 0x1f, 0x04, 0xc2, 0xaf, 0x4f);

static uint16_t g_sensor_val_handle;
static uint16_t g_step_val_handle;
static uint16_t g_sos_val_handle;
static uint16_t g_time_sync_val_handle;
static uint16_t g_journal_transfer_val_handle;
static uint16_t g_journal_ack_val_handle;
static uint16_t g_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint8_t g_own_addr_type;
static _Atomic bool g_sharing_enabled;
static _Atomic bool g_connected;
static ble_telemetry_state_cb_t g_state_callback;
static SemaphoreHandle_t g_journal_tx_mutex;
static TaskHandle_t g_journal_tx_task;
static bool g_journal_notifications_enabled;
static bool g_journal_waiting_for_ack;
static uint8_t g_journal_active_entry_id[VOICE_JOURNAL_ID_SIZE];
static uint16_t g_journal_transfer_token;
static int64_t g_journal_last_send_us;

#define JOURNAL_PROTOCOL_VERSION 1
#define JOURNAL_FRAME_HEADER_SIZE 5
#define JOURNAL_ACK_SIZE 17
#define JOURNAL_RETRY_MS 5000
#define JOURNAL_MAX_RECORD_SIZE \
    (28 + VOICE_JOURNAL_MAX_SYMPTOMS)
#define JOURNAL_MAX_PACKET_SIZE \
    (JOURNAL_FRAME_HEADER_SIZE + JOURNAL_MAX_RECORD_SIZE)

static void write_u64_le(uint8_t *dst, uint64_t value)
{
    for (size_t i = 0; i < 8; i++) {
        dst[i] = (uint8_t)(value >> (i * 8));
    }
}

static size_t encode_journal_record(
    const voice_journal_entry_t *entry,
    uint8_t *record,
    size_t record_capacity)
{
    size_t record_size = 28U + entry->symptom_count;
    if (record_size > record_capacity ||
        entry->symptom_count == 0 ||
        entry->symptom_count > VOICE_JOURNAL_MAX_SYMPTOMS) {
        return 0;
    }

    memcpy(record, entry->entry_id, VOICE_JOURNAL_ID_SIZE);
    record[16] = entry->catalog_version;
    write_u64_le(record + 17, entry->recorded_at_ms);
    record[25] = (uint8_t)entry->utc_offset_minutes;
    record[26] = (uint8_t)((uint16_t)entry->utc_offset_minutes >> 8);
    record[27] = entry->symptom_count;
    memcpy(record + 28, entry->symptom_codes, entry->symptom_count);
    return record_size;
}

static int journal_ack_access(
    uint16_t attr_handle,
    struct ble_gatt_access_ctxt *ctxt)
{
    if (attr_handle != g_journal_ack_val_handle ||
        ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    if (OS_MBUF_PKTLEN(ctxt->om) != JOURNAL_ACK_SIZE) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }

    uint8_t ack[JOURNAL_ACK_SIZE];
    if (os_mbuf_copydata(ctxt->om, 0, sizeof(ack), ack) != 0 ||
        ack[0] != JOURNAL_PROTOCOL_VERSION) {
        return BLE_ATT_ERR_UNLIKELY;
    }

    if (g_journal_tx_mutex == NULL ||
        xSemaphoreTake(g_journal_tx_mutex, portMAX_DELAY) != pdTRUE) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    bool matches_active = g_journal_waiting_for_ack &&
        memcmp(g_journal_active_entry_id, ack + 1,
               VOICE_JOURNAL_ID_SIZE) == 0;
    xSemaphoreGive(g_journal_tx_mutex);
    if (!matches_active) {
        return 0; // A stale or repeated ACK cannot remove another entry.
    }

    esp_err_t err = voice_journal_acknowledge(ack + 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not commit journal ACK: %s",
                 esp_err_to_name(err));
        return BLE_ATT_ERR_UNLIKELY;
    }
    if (xSemaphoreTake(g_journal_tx_mutex, portMAX_DELAY) == pdTRUE) {
        if (memcmp(g_journal_active_entry_id, ack + 1,
                   VOICE_JOURNAL_ID_SIZE) == 0) {
            g_journal_waiting_for_ack = false;
        }
        xSemaphoreGive(g_journal_tx_mutex);
    }
    ESP_LOGI(TAG, "Journal entry acknowledged and removed");
    return 0;
}

static int journal_chr_access_cb(
    uint16_t conn_handle,
    uint16_t attr_handle,
    struct ble_gatt_access_ctxt *ctxt,
    void *arg)
{
    (void)conn_handle;
    (void)arg;
    return journal_ack_access(attr_handle, ctxt);
}

static void send_journal_entry(
    uint16_t conn_handle,
    uint16_t transfer_token,
    const voice_journal_entry_t *entry)
{
    uint8_t record[JOURNAL_MAX_RECORD_SIZE];
    size_t record_size = encode_journal_record(
        entry, record, sizeof(record));
    uint16_t mtu = ble_att_mtu(conn_handle);
    if (record_size == 0 || mtu <= JOURNAL_FRAME_HEADER_SIZE + 3) {
        ESP_LOGE(TAG, "Journal record or negotiated MTU is invalid");
        return;
    }

    size_t segment_capacity = mtu - 3 - JOURNAL_FRAME_HEADER_SIZE;
    size_t fragment_count =
        (record_size + segment_capacity - 1) / segment_capacity;
    if (fragment_count == 0 || fragment_count > UINT8_MAX) {
        ESP_LOGE(TAG, "Journal record needs too many fragments");
        return;
    }

    size_t record_offset = 0;
    for (size_t fragment = 0; fragment < fragment_count; fragment++) {
        uint8_t packet[JOURNAL_MAX_PACKET_SIZE];
        size_t segment_size = record_size - record_offset;
        if (segment_size > segment_capacity) {
            segment_size = segment_capacity;
        }
        packet[0] = JOURNAL_PROTOCOL_VERSION;
        packet[1] = (uint8_t)(transfer_token & 0xff);
        packet[2] = (uint8_t)(transfer_token >> 8);
        packet[3] = (uint8_t)fragment;
        packet[4] = (uint8_t)fragment_count;
        memcpy(packet + JOURNAL_FRAME_HEADER_SIZE,
               record + record_offset, segment_size);

        struct os_mbuf *om = ble_hs_mbuf_from_flat(
            packet, JOURNAL_FRAME_HEADER_SIZE + segment_size);
        if (om == NULL) {
            ESP_LOGE(TAG, "Could not allocate journal notification buffer");
            return;
        }
        int rc = ble_gatts_notify_custom(
            conn_handle, g_journal_transfer_val_handle, om);
        if (rc != 0) {
            if (rc == BLE_HS_ENOTSUP) {
                os_mbuf_free_chain(om);
            }
            ESP_LOGW(TAG, "Journal notification failed: rc=%d", rc);
            return;
        }
        record_offset += segment_size;
    }
}

static void journal_tx_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(250));
        if (g_journal_tx_mutex == NULL ||
            xSemaphoreTake(g_journal_tx_mutex, 0) != pdTRUE) {
            continue;
        }

        int64_t now_us = esp_timer_get_time();
        bool connected = g_conn_handle != BLE_HS_CONN_HANDLE_NONE &&
            atomic_load_explicit(&g_connected, memory_order_relaxed);
        bool timed_out = !g_journal_waiting_for_ack ||
            now_us - g_journal_last_send_us >=
                ((int64_t)JOURNAL_RETRY_MS * 1000);
        bool should_send = connected && g_journal_notifications_enabled &&
            timed_out;
        uint16_t conn_handle = g_conn_handle;
        xSemaphoreGive(g_journal_tx_mutex);
        if (!should_send) {
            continue;
        }

        voice_journal_entry_t entry;
        esp_err_t err = voice_journal_get_oldest(&entry);
        if (err == ESP_ERR_NOT_FOUND) {
            if (xSemaphoreTake(g_journal_tx_mutex, portMAX_DELAY) == pdTRUE) {
                g_journal_waiting_for_ack = false;
                xSemaphoreGive(g_journal_tx_mutex);
            }
            continue;
        }
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Could not read pending journal entry: %s",
                     esp_err_to_name(err));
            vTaskDelay(pdMS_TO_TICKS(JOURNAL_RETRY_MS));
            continue;
        }

        if (xSemaphoreTake(g_journal_tx_mutex, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (g_conn_handle != conn_handle || !g_journal_notifications_enabled) {
            xSemaphoreGive(g_journal_tx_mutex);
            continue;
        }
        g_journal_transfer_token++;
        uint16_t token = g_journal_transfer_token;
        memcpy(g_journal_active_entry_id, entry.entry_id,
               VOICE_JOURNAL_ID_SIZE);
        g_journal_waiting_for_ack = true;
        g_journal_last_send_us = now_us;
        xSemaphoreGive(g_journal_tx_mutex);

        // Retry the entire entry with a fresh token if its ACK does not arrive.
        send_journal_entry(conn_handle, token, &entry);
        if (xSemaphoreTake(g_journal_tx_mutex, portMAX_DELAY) == pdTRUE) {
            if (g_journal_waiting_for_ack &&
                g_journal_transfer_token == token) {
                g_journal_last_send_us = esp_timer_get_time();
            }
            xSemaphoreGive(g_journal_tx_mutex);
        }
    }
}

#define SENSOR_PACKET_V2_SIZE 20
#define SENSOR_PACKET_V2_VERSION 2

#define SENSOR_FLAG_HR_VALID    (1u << 0)
#define SENSOR_FLAG_SPO2_VALID  (1u << 1)

static void write_uint16_le(uint8_t *buf, int idx, uint16_t val)
{
    buf[idx]     = (uint8_t)(val & 0xFF);
    buf[idx + 1] = (uint8_t)(val >> 8);
}

static void write_int16_le(uint8_t *buf, int idx, int16_t val)
{
    uint16_t raw = (uint16_t)val;
    buf[idx]     = (uint8_t)(raw & 0xFF);
    buf[idx + 1] = (uint8_t)(raw >> 8);
}

static void create_sensor_packet_from_readings(
    const sensor_readings_t *readings,
    uint8_t *packet)
{
    memset(packet, 0, SENSOR_PACKET_V2_SIZE);

    // Byte 0: packet format version
    packet[0] = SENSOR_PACKET_V2_VERSION;

    if (!readings) {
        return;
    }

    // Bytes 1-2: heart rate in BPM, uint16 little-endian.
    write_uint16_le(packet, 1, readings->heart_rate_bpm);

    // Byte 3: SpO2 percentage.
    packet[3] = readings->spo2_percent;

    // Byte 4: validity flags.
    if (readings->heart_rate_valid) {
        packet[4] |= SENSOR_FLAG_HR_VALID;
    }
    if (readings->spo2_valid) {
        packet[4] |= SENSOR_FLAG_SPO2_VALID;
    }

    // Bytes 5-6: temperature in 0.01 °C units, signed int16 LE.
    write_int16_le(packet, 5, (int16_t)(readings->temp_c * 100.0f));

    // Bytes 7-12: acceleration in 0.001 g units, signed int16 LE.
    write_int16_le(packet, 7,  (int16_t)(readings->accel_x * 1000.0f));
    write_int16_le(packet, 9,  (int16_t)(readings->accel_y * 1000.0f));
    write_int16_le(packet, 11, (int16_t)(readings->accel_z * 1000.0f));

    // Bytes 13-18: gyro using the same scale as the current packet.
    write_int16_le(packet, 13, (int16_t)(readings->gyro_x * 100.0f));
    write_int16_le(packet, 15, (int16_t)(readings->gyro_y * 100.0f));
    write_int16_le(packet, 17, (int16_t)(readings->gyro_z * 100.0f));

    // Byte 19 is reserved and remains zero.
}

static void print_packet_hex(const uint8_t *packet, size_t len)
{
    char hex_str[64] = {0};
    int offset = 0;
    for (size_t i = 0; i < len; i++) {
        offset += snprintf(hex_str + offset, sizeof(hex_str) - offset, "%02X-", packet[i]);
    }
    if (offset > 0) hex_str[offset - 1] = '\0';
    ESP_LOGI(TAG, "TX BLE Packet Hex: (0x) %s", hex_str);
}

static int sensor_chr_access_cb(uint16_t conn_handle, uint16_t attr_handle,
                                struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    if (attr_handle == g_sensor_val_handle) {
        if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        sensor_readings_t current_readings;
        sensor_hub_get_ble_readings(&current_readings);
        uint8_t packet[SENSOR_PACKET_V2_SIZE];
        create_sensor_packet_from_readings(&current_readings, packet);
        return os_mbuf_append(ctxt->om, packet, sizeof(packet)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    } 
    else if (attr_handle == g_step_val_handle) {
        if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) {
            return BLE_ATT_ERR_UNLIKELY;
        }

        uint32_t count = step_counter_get_count();

        uint8_t buf[4] = {
            (uint8_t)(count & 0xFF),
            (uint8_t)((count >> 8) & 0xFF),
            (uint8_t)((count >> 16) & 0xFF),
            (uint8_t)((count >> 24) & 0xFF)
        };

        return os_mbuf_append(ctxt->om, buf, sizeof(buf)) == 0
            ? 0
            : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    else if (attr_handle == g_sos_val_handle) {
        if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) {
            return BLE_ATT_ERR_UNLIKELY;
        }

        uint8_t active = (sos_get_state() == SOS_STATE_ACTIVE) ? 1 : 0;
        return os_mbuf_append(ctxt->om, &active, sizeof(active)) == 0
            ? 0
            : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    else if (attr_handle == g_time_sync_val_handle) {
        if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
            return BLE_ATT_ERR_UNLIKELY;
        }

        uint8_t time_bytes[8];
        if (OS_MBUF_PKTLEN(ctxt->om) != sizeof(time_bytes)) {
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }
        if (os_mbuf_copydata(ctxt->om, 0, sizeof(time_bytes), time_bytes) != 0) {
            return BLE_ATT_ERR_UNLIKELY;
        }

        uint64_t epoch_ms = 0;
        for (unsigned int i = 0; i < sizeof(time_bytes); i++) {
            epoch_ms |= ((uint64_t)time_bytes[i]) << (8U * i);
        }

        if (epoch_ms < 946684800000ULL || epoch_ms >= 4102444800000ULL) {
            ESP_LOGE(TAG, "BLE time is outside the DS3231 supported range");
            return BLE_ATT_ERR_UNLIKELY;
        }

        esp_err_t rtc_err = rtc_pcf85063_set_epoch_ms(epoch_ms);
        if (rtc_err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to save time to DS3231: %s",
                     esp_err_to_name(rtc_err));
            return BLE_ATT_ERR_UNLIKELY;
        }

        struct timeval tv = {
            .tv_sec = (time_t)(epoch_ms / 1000ULL),
            .tv_usec = (suseconds_t)((epoch_ms % 1000ULL) * 1000ULL),
        };
        if (settimeofday(&tv, NULL) != 0) {
            ESP_LOGE(TAG, "Failed to set system time");
            return BLE_ATT_ERR_UNLIKELY;
        }

        ESP_LOGI(TAG, "System time synchronized from BLE and saved to RTC");
        return 0;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_svc_def g_gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &g_svc_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = &g_sensor_char_uuid.u,
                .access_cb = sensor_chr_access_cb,
                .val_handle = &g_sensor_val_handle,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
            },
            {
                .uuid = &g_step_char_uuid.u,
                .access_cb = sensor_chr_access_cb,
                .val_handle = &g_step_val_handle,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
            },
            {
                .uuid = &g_sos_char_uuid.u,
                .access_cb = sensor_chr_access_cb,
                .val_handle = &g_sos_val_handle,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
            },
            {
                .uuid = &g_time_sync_char_uuid.u,
                .access_cb = sensor_chr_access_cb,
                .val_handle = &g_time_sync_val_handle,
                .flags = BLE_GATT_CHR_F_WRITE,
            },
            {
                .uuid = &g_journal_transfer_char_uuid.u,
                .access_cb = journal_chr_access_cb,
                .val_handle = &g_journal_transfer_val_handle,
                .flags = BLE_GATT_CHR_F_NOTIFY,
            },
            {
                .uuid = &g_journal_ack_char_uuid.u,
                .access_cb = journal_chr_access_cb,
                .val_handle = &g_journal_ack_val_handle,
                .flags = BLE_GATT_CHR_F_WRITE,
            },
            { 0 }
        },
    },
    { 0 }
};

static void report_ble_state(ble_telemetry_state_t state)
{
    if (g_state_callback != NULL) {
        g_state_callback(state);
    }
}

static int ble_gap_event_cb(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            if (xSemaphoreTake(g_journal_tx_mutex, portMAX_DELAY) == pdTRUE) {
                g_journal_notifications_enabled = false;
                g_journal_waiting_for_ack = false;
                g_journal_last_send_us = 0;
                xSemaphoreGive(g_journal_tx_mutex);
            }
            g_conn_handle = event->connect.conn_handle;
            atomic_store_explicit(&g_connected, true, memory_order_relaxed);
            ESP_LOGI(TAG, "BLE Client Connected!");
            report_ble_state(BLE_TELEMETRY_STATE_CONNECTED);
        } else {
            if (atomic_load_explicit(
                    &g_sharing_enabled, memory_order_relaxed)) {
                ble_telemetry_start();
            } else {
                report_ble_state(BLE_TELEMETRY_STATE_STOPPED);
            }
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        if (xSemaphoreTake(g_journal_tx_mutex, portMAX_DELAY) == pdTRUE) {
            g_journal_notifications_enabled = false;
            g_journal_waiting_for_ack = false;
            g_journal_last_send_us = 0;
            xSemaphoreGive(g_journal_tx_mutex);
        }
        g_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        atomic_store_explicit(&g_connected, false, memory_order_relaxed);
        ESP_LOGI(TAG, "BLE Disconnected.");
        if (atomic_load_explicit(
                &g_sharing_enabled, memory_order_relaxed)) {
            ble_telemetry_start();
        } else {
            report_ble_state(BLE_TELEMETRY_STATE_STOPPED);
        }
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == g_journal_transfer_val_handle &&
            xSemaphoreTake(g_journal_tx_mutex, portMAX_DELAY) == pdTRUE) {
            g_journal_notifications_enabled =
                event->subscribe.cur_notify != 0;
            g_journal_waiting_for_ack = false;
            if (g_journal_notifications_enabled) {
                g_journal_last_send_us = 0;
            }
            xSemaphoreGive(g_journal_tx_mutex);
        }
        break;
    }
    return 0;
}

void ble_telemetry_start(void)
{
    atomic_store_explicit(
        &g_sharing_enabled, true, memory_order_relaxed);

    struct ble_gap_adv_params adv_params;
    struct ble_hs_adv_fields adv_fields;
    struct ble_hs_adv_fields rsp_fields;

    memset(&adv_fields, 0, sizeof(adv_fields));
    adv_fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    adv_fields.uuids128 = &g_svc_uuid;
    adv_fields.num_uuids128 = 1;
    adv_fields.uuids128_is_complete = 1;

    ble_gap_adv_set_fields(&adv_fields);

    memset(&rsp_fields, 0, sizeof(rsp_fields));
    rsp_fields.name = (uint8_t *)DEVICE_NAME;
    rsp_fields.name_len = strlen(DEVICE_NAME);
    rsp_fields.name_is_complete = 1;

    ble_gap_adv_rsp_set_fields(&rsp_fields);

    memset(&adv_params, 0, sizeof(adv_params));
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;

    int rc = ble_gap_adv_start(
        g_own_addr_type, NULL, BLE_HS_FOREVER, &adv_params,
        ble_gap_event_cb, NULL);
    if (rc == 0) {
        ESP_LOGI(TAG, "BLE Advertising Started: %s", DEVICE_NAME);
        report_ble_state(BLE_TELEMETRY_STATE_ADVERTISING);
    } else {
        atomic_store_explicit(
            &g_sharing_enabled, false, memory_order_relaxed);
        ESP_LOGE(TAG, "BLE advertising failed to start: rc=%d", rc);
        report_ble_state(BLE_TELEMETRY_STATE_STOPPED);
    }
}

void ble_telemetry_stop(void)
{
    atomic_store_explicit(
        &g_sharing_enabled, false, memory_order_relaxed);
    atomic_store_explicit(&g_connected, false, memory_order_relaxed);
    if (g_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(g_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        g_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        ESP_LOGI(TAG, "BLE Connection Terminated.");
    }
    ble_gap_adv_stop();
    ESP_LOGI(TAG, "BLE Advertising Stopped.");
    report_ble_state(BLE_TELEMETRY_STATE_STOPPED);
}

void ble_telemetry_set_state_callback(ble_telemetry_state_cb_t callback)
{
    g_state_callback = callback;
}

bool ble_telemetry_is_connected(void)
{
    return atomic_load_explicit(&g_connected, memory_order_relaxed);
}

static void nimble_on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &g_own_addr_type);
}

static void nimble_host_task(void *param)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t ble_telemetry_init(void)
{
    g_journal_tx_mutex = xSemaphoreCreateMutex();
    if (g_journal_tx_mutex == NULL) {
        return ESP_ERR_NO_MEM;
    }
    nimble_port_init();
    ble_hs_cfg.sync_cb = nimble_on_sync;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_gatts_count_cfg(g_gatt_svcs);
    ble_gatts_add_svcs(g_gatt_svcs);
    ble_svc_gap_device_name_set(DEVICE_NAME);

    nimble_port_freertos_init(nimble_host_task);
    if (xTaskCreate(journal_tx_task, "journal_tx", 4096, NULL,
                    tskIDLE_PRIORITY + 1, &g_journal_tx_task) != pdPASS) {
        vSemaphoreDelete(g_journal_tx_mutex);
        g_journal_tx_mutex = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void ble_telemetry_notify_readings(const sensor_readings_t *readings)
{
    if (g_conn_handle != BLE_HS_CONN_HANDLE_NONE && readings) {
        uint8_t packet[SENSOR_PACKET_V2_SIZE];
        create_sensor_packet_from_readings(readings, packet);
        print_packet_hex(packet, sizeof(packet));
        struct os_mbuf *om = ble_hs_mbuf_from_flat(packet, sizeof(packet));
        if (om) {
            int rc = ble_gatts_notify_custom(g_conn_handle, g_sensor_val_handle, om);
            if (rc != 0) {
                ESP_LOGE(TAG, "Failed to send sensor telemetry notification; rc=%d", rc);
            }
        } else {
            ESP_LOGE(TAG, "Failed to allocate mbuf for sensor telemetry notification");
        }
    }
}

void ble_telemetry_notify_step_count(uint32_t step_count)
{
    if (g_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        uint8_t buf[4] = {
            (uint8_t)(step_count & 0xFF),
            (uint8_t)((step_count >> 8) & 0xFF),
            (uint8_t)((step_count >> 16) & 0xFF),
            (uint8_t)((step_count >> 24) & 0xFF)
        };
        struct os_mbuf *om = ble_hs_mbuf_from_flat(buf, sizeof(buf));
        if (om) {
            int rc = ble_gatts_notify_custom(g_conn_handle, g_step_val_handle, om);
            if (rc != 0) {
                ESP_LOGE(TAG, "Failed to send step count notification; rc=%d", rc);
            }
        } else {
            ESP_LOGE(TAG, "Failed to allocate mbuf for step count notification");
        }
    }
}

void ble_telemetry_notify_sos_status(bool active)
{
    if (g_conn_handle == BLE_HS_CONN_HANDLE_NONE) {
        return;
    }

    uint8_t value = active ? 1 : 0;
    struct os_mbuf *om = ble_hs_mbuf_from_flat(&value, sizeof(value));
    if (!om) {
        ESP_LOGE(TAG, "Failed to allocate mbuf for SOS status notification");
        return;
    }

    int rc = ble_gatts_notify_custom(g_conn_handle, g_sos_val_handle, om);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to send SOS status notification; rc=%d", rc);
    }
}
