# HealthSync Watch

HealthSync is ESP32-S3 smartwatch firmware for the Waveshare 1.8-inch Touch AMOLED board. It displays sensor readings, tracks movement, detects possible falls and lets the wearer log symptoms by voice. A companion Flutter Android app receives updates over Bluetooth Low Energy (BLE).

The watch recognizes symptom commands offline. If the phone is disconnected, the watch keeps saved entries in non-volatile storage (NVS) for later synchronization.

## Features

- **Vitals** — View estimated heart rate, blood oxygen saturation (SpO₂) and contact temperature.
- **Activity** — Track steps using accelerometer and gyroscope data.
- **Fall detection and SOS** — Review a possible fall during a cancellation countdown. The watch can sound an alert and report SOS status to the phone.
- **Voice Symptoms** — Record up to four distinct symptoms per entry using a predefined vocabulary.
- **Watch controls** — Check battery status, adjust settings and synchronize the clock with the phone.

## System architecture

```mermaid
flowchart LR
    Optical[Optical and temperature sensors] --> Hub[Sensor hub]
    IMU[Motion sensor] --> Steps[Step counter]
    IMU --> SOS[Fall detection and SOS]
    Mic[Microphone] --> Voice[ESP-SR recognition]
    Voice --> VoiceUI[Voice Symptoms screen]
    Hub --> UI[LVGL dashboard]
    Steps --> UI
    SOS --> UI
    VoiceUI -->|Save entry| Journal[(NVS journal)]
    Journal --> BLE[BLE service]
    Hub --> BLE
    Steps --> BLE
    SOS --> BLE
    BLE <-->|Readings, alerts, journal and time sync| Phone[Android app]
```

## Hardware

| Component | Role |
| --- | --- |
| ESP32-S3 | Microcontroller with 16 MB flash and octal PSRAM configured |
| SH8601 | 1.8-inch, 368 × 448 AMOLED display over QSPI |
| Capacitive touch | Uses the CST816S-compatible touch driver |
| MAX30102 | Optical pulse and SpO₂ sensing |
| MAX30205 | Contact temperature sensing |
| QMI8658 | Accelerometer and gyroscope |
| PCF85063 | Real-time clock |
| AXP2101 | Power management and battery monitoring |
| TCA9554 | I/O expansion |
| ES8311 | Microphone input and speaker output |

## Build and flash

Use **ESP-IDF v5.5.5** with its environment activated. The project targets `esp32s3` and uses FreeRTOS, LVGL 8, ESP-SR 2.4.7 and NimBLE. See the [component manifest](main/idf_component.yml) and [dependency lockfile](dependencies.lock) for dependencies.

### Prepare the workspace

The [top-level CMake file](CMakeLists.txt) expects the ESP-IDF version of XPowersLib from the Waveshare board examples. The copy under `components/XPowersLib` lacks the required `CMakeLists.txt`. A standalone clone needs this additional dependency.

Place the firmware and the Waveshare example component in the following relative locations.

```text
ESP32-S3-Touch-AMOLED-1.8/
├── examples/esp-idf/90_axp2101_pmu/components/XPowersLib/
│   ├── CMakeLists.txt
│   └── src/
└── firmware/healthsync/     ← this repository
```

### Build and install

Run these commands from the firmware repository root. Use a fresh output directory to avoid reusing the checked-in CMake cache. Replace `/dev/ttyACM0` with your board's serial port.

```bash
idf.py -B build-local build
idf.py -B build-local -p /dev/ttyACM0 flash monitor
```

Keep the supplied [sdkconfig](sdkconfig) and [partition table](partitions.csv) together. The layout reserves 3 MiB for the application and 4 MiB for the speech model. Use a full flash for initial setup so the watch receives the speech model. Exit the serial monitor with `Ctrl+]`.

## Voice journal

1. Open **Voice Symptoms** and wait for recognition to initialize.
2. Tap **START** and speak a supported symptom. If the watch finds no match, tap **ADD** to try again.
3. Tap **ADD** to record another symptom or **DELETE** to remove the most recent one. The watch ignores duplicates.
4. Tap **SAVE ENTRY** to queue the entry for the phone.

The journal holds **16 pending entries**. Each entry contains a UUID, recording time, UTC offset, catalog version and symptom codes. The watch stores a zero timestamp when its clock is invalid. The current offset is fixed at UTC+08:00.

## BLE communication

Connect to **HealthSync Watch**. The [BLE implementation](main/ble_telemetry.c) defines the GATT service, packet formats and transfer logic.

| Characteristic | Phone operation |
| --- | --- |
| Sensor telemetry | Read or subscribe to readings |
| Step count | Read or subscribe to the current count |
| SOS status | Read or subscribe to alert state changes |
| Time sync | Write the watch time |
| Journal transfer | Subscribe to entry fragments |
| Journal acknowledgement | Write the matching acknowledgement |

For readings, steps and SOS status, subscribe first and then read the current value. For journal synchronization, subscribe to `4fafc203-1fb5-459e-8fcc-c5c9c331914b`, reassemble each entry and acknowledge it through `4fafc204-1fb5-459e-8fcc-c5c9c331914b` after saving it.

The watch retries the entire entry after five seconds without an acknowledgement. The phone should use the entry UUID to prevent duplicate records. The watch removes a matching entry only after the NVS update succeeds.

## Source guide

| Path | Responsibility |
| --- | --- |
| [main/main.c](main/main.c) | Startup and hardware initialization |
| [main/ui/](main/ui/) | LVGL screens, navigation and controls |
| [main/sensor_hub.c](main/sensor_hub.c) and [main/ppg_processor.c](main/ppg_processor.c) | Sensor readings and optical signal processing |
| [main/step_counter.c](main/step_counter.c) and [main/sos_manager.c](main/sos_manager.c) | Step counting, fall detection and SOS state |
| [main/voice_input.c](main/voice_input.c) and [main/voice_journal.c](main/voice_journal.c) | Speech recognition and persistent journal |
| [main/ble_telemetry.c](main/ble_telemetry.c) | BLE communication with the phone |
| [components/](components/) | Board support and local libraries |

## Limitations

HealthSync is a prototype for educational use. Its readings have not been clinically validated. Motion and sensor contact can affect measurements. Fall detection can miss events or trigger false alarms, and phone alerts depend on connectivity and the companion app. Do not rely on the watch for diagnosis or emergency assistance.
