# HealthSync Watch ESP-IDF Firmware
**ESP-IDF Version:** 5.5.5

**Hardware Details:**
*ESP32-S3 microcontroller
*1.8-inch AMOLED display, driven by an SH8601 controller
*CST816S capacitive touch controller
*MAX30102 optical sensor for pulse/SpO₂ readings
*MAX30205 temperature sensor
*QMI8658 accelerometer and gyroscope
*PCF85063 real-time clock
*AXP2101 power-management and battery-monitoring chip
*TCA9554 I/O expander
*Microphone and speaker audio codec (ES8311)

**AMOLED Resolution:** 368 × 448 pixels

## Voice Symptoms GUI notes

- Voice Symptoms is one LVGL screen with state-driven content; keep the loading screen and on-device ESP-SR MultiNet/AFE recognition.
- The header is at y=15 with a 48 px height. The centered status label starts at y=88; the scrollable symptom box is 328 × 100 px at y=160.
- Loading/listening hide the buttons; ready shows START/CANCEL; no-match with an empty list shows ADD/CANCEL; a collected list shows ADD/DELETE/SAVE ENTRY; unavailable shows RETURN. Back gesture is blocked in every state except ready.
- Text inherits `LV_FONT_DEFAULT` (Montserrat 28 px). The header title has its own 26 px style.
- Wide buttons use `VOICE_BUTTON_WIDTH` (318 px) × 70 px. In the collected state, ADD and DELETE are each 153 × 70 px with 25 px side margins and a 12 px gap; SAVE ENTRY is wide and sits in the lower row.
- The collected-state DELETE action removes the most recently added symptom. Repeated symptoms are ignored; the in-memory session holds up to four symptoms.
- Right-swipe back is allowed only in the ready state. On screen unload, signal voice cancellation immediately and defer `voice_input_leave()` until LVGL releases its lock. Re-entering resets the session and starts voice initialization again.
- SAVE ENTRY writes a durable pending entry to the watch's 16-entry NVS journal. Entries retain a UUID, UTC recording time (zero means the watch clock was invalid), watch-local UTC offset, catalog version, and up to four symptom codes.
- Journal Transfer (`4fafc203-1fb5-459e-8fcc-c5c9c331914b`) notifies pending records after the phone subscribes. Journal Acknowledgement (`4fafc204-1fb5-459e-8fcc-c5c9c331914b`) removes only a matching entry after the NVS update succeeds. The watch retries the complete entry every five seconds until acknowledged.
- SH8601 QSPI partial redraws use `lvgl_rounder_cb` to align x bounds to even/odd pixel edges. Keep `lv_disp_flush_ready()` tied to the color-transfer completion callback so LVGL does not reuse a buffer during DMA.

