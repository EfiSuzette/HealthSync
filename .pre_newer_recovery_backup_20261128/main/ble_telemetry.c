#include "ble_telemetry.h"
#include "step_counter.h"
#include "sos_manager.h"
#include "esp_log.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include <stdio.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/time.h>

#include "rtc_pcf85063.h"
#include "symptom_journal.h"
#include "voice_commands.h"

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

// Voice-result characteristic UUID:
// d5a17b21-6e4c-4f83-9a22-7c4d31b6e001
static const ble_uuid128_t g_voice_char_uuid =
    BLE_UUID128_INIT(0x01, 0xe0, 0xb6, 0x31,
                     0x4d, 0x7c, 0x22, 0x9a,
                     0x83, 0x4f, 0x4c, 0x6e,
                     0x21, 0x7b, 0xa1, 0xd5);

static const ble_uuid128_t g_time_sync_char_uuid =
    BLE_UUID128_INIT(0x01, 0x00, 0xb7, 0xc2,
                     0x40, 0x5a, 0x70, 0x8d,
                     0x92, 0x4b, 0x31, 0x6a,
                     0x01, 0x00, 0x0f, 0x8c);

static const ble_uuid128_t g_journal_char_uuid =
    BLE_UUID128_INIT(0x02, 0xe0, 0xb6, 0x31,
                     0x4d, 0x7c, 0x22, 0x9a,
                     0x83, 0x4f, 0x4c, 0x6e,
                     0x21, 0x7b, 0xa1, 0xd5);
static const ble_uuid128_t g_journal_ack_char_uuid =
    BLE_UUID128_INIT(0x03, 0xe0, 0xb6, 0x31,
                     0x4d, 0x7c, 0x22, 0x9a,
                     0x83, 0x4f, 0x4c, 0x6e,
                     0x21, 0x7b, 0xa1, 0xd5);

static uint16_t g_sensor_val_handle;
static uint16_t g_step_val_handle;
static uint16_t g_sos_val_handle;
static uint16_t g_voice_val_handle;
static uint16_t g_time_sync_val_handle;
static uint16_t g_journal_val_handle;
static uint16_t g_journal_ack_val_handle;
static uint16_t g_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint8_t g_own_addr_type;
static _Atomic bool g_sharing_enabled;
static _Atomic bool g_connected;
static _Atomic bool g_journal_notify_enabled;
static _Atomic bool g_journal_syncing;
static ble_telemetry_state_cb_t g_state_callback;

#define SENSOR_PACKET_V2_SIZE 20
#define SENSOR_PACKET_V2_VERSION 2
#define JOURNAL_PACKET_VERSION 2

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
    if (attr_handle == g_journal_ack_val_handle) {
        if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR ||
            OS_MBUF_PKTLEN(ctxt->om) != 4) {
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }

        uint8_t bytes[4];
        if (os_mbuf_copydata(ctxt->om, 0, sizeof(bytes), bytes) != 0) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        uint32_t session_id = (uint32_t)bytes[0] |
            ((uint32_t)bytes[1] << 8) |
            ((uint32_t)bytes[2] << 16) |
            ((uint32_t)bytes[3] << 24);
        esp_err_t err = symptom_journal_acknowledge(session_id);
        return (err == ESP_OK || err == ESP_ERR_NOT_FOUND)
            ? 0 : BLE_ATT_ERR_UNLIKELY;
    }

    if (attr_handle == g_sensor_val_handle) {
        if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        sensor_readings_t current_readings;
        sensor_hub_get_readings(&current_readings);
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

        uint8_t active = (sos_get_state() == SOS_STATE_ACTIVE_LOCAL) ? 1 : 0;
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
                .uuid = &g_voice_char_uuid.u,
                .access_cb = sensor_chr_access_cb,
                .val_handle = &g_voice_val_handle,
                .flags = BLE_GATT_CHR_F_NOTIFY,
            },
            {
                .uuid = &g_time_sync_char_uuid.u,
                .access_cb = sensor_chr_access_cb,
                .val_handle = &g_time_sync_val_handle,
                .flags = BLE_GATT_CHR_F_WRITE,
            },
            {
                .uuid = &g_journal_char_uuid.u,
                .access_cb = sensor_chr_access_cb,
                .val_handle = &g_journal_val_handle,
                .flags = BLE_GATT_CHR_F_NOTIFY,
            },
            {
                .uuid = &g_journal_ack_char_uuid.u,
                .access_cb = sensor_chr_access_cb,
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
            g_conn_handle = event->connect.conn_handle;
            atomic_store_explicit(&g_connected, true, memory_order_relaxed);
            atomic_store_explicit(&g_journal_notify_enabled, false,
                                  memory_order_relaxed);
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
        g_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        atomic_store_explicit(&g_connected, false, memory_order_relaxed);
        atomic_store_explicit(&g_journal_notify_enabled, false,
                              memory_order_relaxed);
        ESP_LOGI(TAG, "BLE Disconnected.");
        if (atomic_load_explicit(
                &g_sharing_enabled, memory_order_relaxed)) {
            ble_telemetry_start();
        } else {
            report_ble_state(BLE_TELEMETRY_STATE_STOPPED);
        }
        break;
    case BLE_GAP_EVENT_SUBSCRIBE:
        if (event->subscribe.attr_handle == g_journal_val_handle) {
            atomic_store_explicit(&g_journal_notify_enabled,
                                  event->subscribe.cur_notify,
                                  memory_order_relaxed);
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
    atomic_store_explicit(&g_journal_notify_enabled, false,
                          memory_order_relaxed);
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
    nimble_port_init();
    ble_hs_cfg.sync_cb = nimble_on_sync;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_gatts_count_cfg(g_gatt_svcs);
    ble_gatts_add_svcs(g_gatt_svcs);
    ble_svc_gap_device_name_set(DEVICE_NAME);

    nimble_port_freertos_init(nimble_host_task);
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

void ble_telemetry_notify_voice_text(const char *text)
{
    if (g_conn_handle == BLE_HS_CONN_HANDLE_NONE || text == NULL || text[0] == '\0') {
        return;
    }

    size_t len = strlen(text);

    // Default BLE MTU 23 allows up to 20 notification value bytes.
    if (len > 20) {
        ESP_LOGW(TAG, "Voice text is too long for one notification");
        return;
    }

    struct os_mbuf *om = ble_hs_mbuf_from_flat(text, len);
    if (om == NULL) {
        ESP_LOGE(TAG, "Failed to allocate mbuf for voice text");
        return;
    }

    int rc = ble_gatts_notify_custom(g_conn_handle, g_voice_val_handle, om);
    if (rc != 0) {
        ESP_LOGE(TAG, "Failed to send voice text notification; rc=%d", rc);
    }
}

static int notify_journal_packet(const uint8_t *packet, size_t length)
{
    if (!ble_telemetry_is_connected() ||
        !atomic_load_explicit(&g_journal_notify_enabled, memory_order_relaxed)) {
        return BLE_HS_ENOTCONN;
    }

    struct os_mbuf *om = ble_hs_mbuf_from_flat(packet, length);
    if (om == NULL) {
        return BLE_HS_ENOMEM;
    }
    return ble_gatts_notify_custom(g_conn_handle, g_journal_val_handle, om);
}

static void write_uint32_le(uint8_t *buffer, size_t offset, uint32_t value)
{
    for (unsigned int i = 0; i < 4; i++) {
        buffer[offset + i] = (uint8_t)(value >> (8U * i));
    }
}

void ble_telemetry_sync_symptom_journal(void)
{
    bool expected = false;
    if (!ble_telemetry_is_connected() ||
        !atomic_load_explicit(&g_journal_notify_enabled, memory_order_relaxed) ||
        !atomic_compare_exchange_strong_explicit(
            &g_journal_syncing, &expected, true,
            memory_order_relaxed, memory_order_relaxed)) {
        return;
    }

    symptom_journal_record_t records[SYMPTOM_JOURNAL_MAX_SESSIONS];
    size_t count = symptom_journal_pending_count();
    if (count > SYMPTOM_JOURNAL_MAX_SESSIONS) {
        count = SYMPTOM_JOURNAL_MAX_SESSIONS;
    }
    for (size_t i = 0; i < count; i++) {
        if (symptom_journal_get_pending(i, &records[i]) != ESP_OK) {
            count = i;
            break;
        }
    }

    for (size_t i = 0; i < count; i++) {
        const symptom_journal_record_t *record = &records[i];
        uint8_t header[15] = { JOURNAL_PACKET_VERSION, 1 };
        write_uint32_le(header, 2, record->session_id);
        for (unsigned int b = 0; b < 8; b++) {
            header[6 + b] = (uint8_t)(record->timestamp_ms >> (8U * b));
        }
        header[14] = record->symptom_count;
        int rc = notify_journal_packet(header, sizeof(header));

        for (uint8_t symptom_index = 0;
             rc == 0 && symptom_index < record->symptom_count;
             symptom_index++) {
            const char *text =
                voice_command_text(record->symptom_ids[symptom_index]);
            if (text == NULL || text[0] == '\0') {
                rc = BLE_ATT_ERR_UNLIKELY;
                break;
            }

            size_t text_length = strlen(text);
            if (text_length > UINT8_MAX) {
                rc = BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
                break;
            }

            for (uint8_t offset = 0; rc == 0 && offset < text_length;) {
                uint8_t packet[20] = { JOURNAL_PACKET_VERSION, 2 };
                write_uint32_le(packet, 2, record->session_id);
                packet[6] = symptom_index;
                packet[7] = (uint8_t)text_length;
                packet[8] = offset;
                uint8_t chunk_length = text_length - offset;
                if (chunk_length > 11) {
                    chunk_length = 11;
                }
                memcpy(&packet[9], &text[offset], chunk_length);
                rc = notify_journal_packet(packet, 9 + chunk_length);
                offset += chunk_length;
            }
        }

        if (rc == 0) {
            uint8_t end[7] = { JOURNAL_PACKET_VERSION, 3 };
            write_uint32_le(end, 2, record->session_id);
            end[6] = record->symptom_count;
            rc = notify_journal_packet(end, sizeof(end));
        }

        if (rc != 0) {
            ESP_LOGW(TAG, "Journal sync paused for session %lu; rc=%d",
                     (unsigned long)record->session_id, rc);
            break;
        }
    }

    atomic_store_explicit(&g_journal_syncing, false, memory_order_relaxed);
}
