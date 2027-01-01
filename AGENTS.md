# HealthSync Watch Firmware
- **Hardware & Framework:** Refer to `README.md` for target MCU (ESP32-S3), ESP-IDF v5.5.5, display/sensor ICs, and 368x448 AMOLED resolution.
- **ESP-IDF APIs:** Use ESP-IDF v5.5.5 APIs only (e.g., new `driver/i2c_master.h` driver, not legacy `driver/i2c.h`).
- **Memory & PSRAM:** Prefer static allocation and bounded buffers; place large display framebuffers in OPI PSRAM rather than internal SRAM.
- **Concurrency & ISRs:** Keep ISRs minimal (set flags or notify FreeRTOS tasks); use `volatile` for shared ISR variables; protect shared I2C/SPI buses with mutexes.
- **Error Handling:** Always check and log `esp_err_t` return values (`ESP_ERROR_CHECK` or explicit error handling) on all HAL, I2C, SPI, and driver calls.
