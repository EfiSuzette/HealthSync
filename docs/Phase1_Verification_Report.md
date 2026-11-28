# HealthSync — Phase 1 Verification Report

> **Assessment-only.** No files were created, edited, or deleted during this inspection.
> All findings cite the actual active source files under `main/`. Backup directories were not examined.

---

## 1. LVGL Concurrency Verification

### 1.1 Where `lv_timer_handler()` Is Called

There are exactly **two** call sites for `lv_timer_handler()` in the active source tree:

| Location | Line | Protected by mutex? |
|---|---|---|
| `main/main.c` | 45 | ❌ **No** |
| `main/ui_manager.c` (`ui_manager_task_handler`) | 523 | ✅ Yes |

#### main/main.c — The Unprotected Call

```c
// main/main.c:44-47
while (1) {
    lv_timer_handler();        // <- LVGL render cycle, no mutex taken
    vTaskDelay(pdMS_TO_TICKS(10));
}
```

`app_main` runs as FreeRTOS task `main` (priority 1 by default). `lv_timer_handler()` is called here
directly, **without first taking `lvgl_mux`**.

#### main/ui_manager.c — The Protected Wrapper (Not Used by main.c)

```c
// main/ui_manager.c:520-526
void ui_manager_task_handler(void)
{
    if (xSemaphoreTakeRecursive(lvgl_mux, pdMS_TO_TICKS(10)) == pdTRUE) {
        lv_timer_handler();
        xSemaphoreGiveRecursive(lvgl_mux);
    }
}
```

`ui_manager_task_handler()` exists and correctly wraps `lv_timer_handler()` inside the recursive mutex.
**However, `main.c` never calls it.** `main.c` calls `lv_timer_handler()` directly.

### 1.2 Mutex Acquisition in UI Update Functions

All three UI update functions correctly acquire the same recursive mutex before touching any LVGL object:

| Function | File | Mutex Take Line | Mutex Give Line |
|---|---|---|---|
| `ui_update_sensor_readings()` | ui_manager.c | 538 | 581 |
| `ui_update_step_count()` | ui_manager.c | 586 | 590 |
| `ui_update_ble_status()` | ui_manager.c | 598 | 638 |

### 1.3 Concurrent Access From `sensor_task`

`sensor_task` in `sensor_hub.c` runs at FreeRTOS priority 3, the main loop at priority 1.
In any 20 ms cycle, `sensor_task` can call:

- `ui_update_step_count()` (line 221) — if a step is detected
- `ui_update_sensor_readings()` (line 234) — every 10 ticks (~200 ms)

Both calls acquire `lvgl_mux`, execute LVGL label-set APIs, then release. Concurrently, the
`main` task calls bare `lv_timer_handler()` without the mutex. Because these operations run
on different tasks and LVGL's internal renderer is not thread-safe, there is a real, unprotected
concurrent access window.

### 1.4 `lv_tick_inc()` in `lvgl_tick_task`

`lvgl_tick_task` calls `lv_tick_inc(10)` at `ui_manager.c:117` (priority 5) without the mutex.
This is expected and correct: `lv_tick_inc` is documented as interrupt/task safe in LVGL 8 because
it only atomically increments a counter. This is **not** a concurrency risk.

### 1.5 Additional Unsynchronised LVGL Calls

`lv_scr_load_anim()` is called from event callbacks (`nav_to_ble_cb`, `gest_back_to_dashboard_cb`,
etc. at lines 134, 141, 148, 155, 164). These callbacks fire from inside `lv_timer_handler()`, which
itself runs inside the main task's unprotected call. In normal operation these are not concurrent with
`sensor_task` updates because LVGL dispatches events serially inside `lv_timer_handler()`. However,
the underlying problem remains that the outer `lv_timer_handler()` call has no mutex protection.

### 1.6 Verified Defect and Smallest Safe Correction

**Defect (confirmed):** `main/main.c:45` calls `lv_timer_handler()` directly without acquiring
`lvgl_mux`, while `sensor_task` (priority 3 > main priority 1) calls `ui_update_*` functions
that do acquire `lvgl_mux` and then call LVGL APIs. The mutex provides no protection because
one side of the shared resource never takes it.

**Smallest safe correction (do not apply yet):**
Replace the direct `lv_timer_handler()` call at `main.c:45` with the already-implemented
`ui_manager_task_handler()`. This is a single-line substitution that makes the locking
symmetric on both sides:

```
// main.c line 45: replace
lv_timer_handler();
// with
ui_manager_task_handler();
```

No other file needs changing for this fix. The recursive mutex is already created at
`ui_manager.c:459` and the wrapper already exists at `ui_manager.c:520-526`.

---

## 2. BLE State Verification

### 2.1 Call Sites of `ui_update_ble_status()`

A full grep across all active source files shows **three** call sites:

| File | Line | State Argument |
|---|---|---|
| ui_manager.c | 174 | `BLE_UI_STATE_ADVERTISING` (inside `ble_toggle_btn_cb`) |
| ui_manager.c | 177 | `BLE_UI_STATE_STOPPED` (inside `ble_toggle_btn_cb`) |
| ui_manager.c | 510 | `current_ble_state` = `BLE_UI_STATE_STOPPED` (during `ui_manager_init`) |

**`ble_telemetry.c` contains zero calls to `ui_update_ble_status()`.** The function is not
included in `ble_telemetry.h` and is not referenced anywhere in the BLE module.

### 2.2 The Toggle Button Callback

```c
// ui_manager.c:169-180
static void ble_toggle_btn_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_CLICKED) {
        if (current_ble_state == BLE_UI_STATE_STOPPED) {
            ble_telemetry_start();
            ui_update_ble_status(BLE_UI_STATE_ADVERTISING);  // line 174
        } else {
            ble_telemetry_stop();
            ui_update_ble_status(BLE_UI_STATE_STOPPED);       // line 177
        }
    }
}
```

When the button is **not** in `BLE_UI_STATE_STOPPED`, pressing it calls `ble_telemetry_stop()` and
sets the badge to STOPPED. When already stopped, it starts advertising and sets the badge to
ADVERTISING. **The `BLE_UI_STATE_CONNECTED` state is never set from this button**, and once a
client connects, the only path back to STOPPED is through the button again.

### 2.3 The GAP Event Callback

```c
// ble_telemetry.c:133-151
static int ble_gap_event_cb(struct ble_gap_event *event, void *arg)
{
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            g_conn_handle = event->connect.conn_handle;
            ESP_LOGI(TAG, "BLE Client Connected!");
            // <- No call to ui_update_ble_status(BLE_UI_STATE_CONNECTED)
        } else {
            ble_telemetry_start();
        }
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        g_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        ESP_LOGI(TAG, "BLE Disconnected.");
        ble_telemetry_start();
        // <- No call to ui_update_ble_status(BLE_UI_STATE_ADVERTISING)
        break;
    }
    return 0;
}
```

Neither `BLE_GAP_EVENT_CONNECT` (success path) nor `BLE_GAP_EVENT_DISCONNECT` calls
`ui_update_ble_status()`.

### 2.4 Accurate BLE State Representation

| Scenario | Hardware BLE State | UI Badge Displayed | Accurate? |
|---|---|---|---|
| After boot | Stopped | "BLE: STOPPED" | ✅ Yes |
| User taps "START TELEMETRY" | Advertising | "BLE: ADV..." | ✅ Yes |
| Client connects | Connected | "BLE: ADV..." (unchanged) | ❌ **No** |
| Client disconnects | Advertising (auto-restart) | "BLE: ADV..." (unchanged) | ✅ Coincidentally correct |
| User taps "STOP TELEMETRY" while connected | Stopped | "BLE: STOPPED" | ✅ Yes |

**Verified defect:** The `BLE: ACTIVE` / `STATE: CONNECTED` UI state is fully implemented in
`ui_update_ble_status()` (lines 609-612, 630-635) but is never triggered because
`ble_gap_event_cb` does not call it on `BLE_GAP_EVENT_CONNECT`.

Additionally, the button toggle logic at `ui_manager.c:172` uses a simple binary test
(`current_ble_state == BLE_UI_STATE_STOPPED`). If a client connects (actual state: CONNECTED)
and the user taps the button, the condition is false (state is ADVERTISING per UI), so it calls
`ble_telemetry_stop()` and updates to STOPPED — this part works, but is coincidental.

### 2.5 Smallest Required Change

The fix requires adding two calls to `ble_gap_event_cb()` in `ble_telemetry.c`:

- On `BLE_GAP_EVENT_CONNECT` (status == 0): call `ui_update_ble_status(BLE_UI_STATE_CONNECTED)`
- On `BLE_GAP_EVENT_DISCONNECT`: call `ui_update_ble_status(BLE_UI_STATE_ADVERTISING)` (because
  `ble_telemetry_start()` immediately restarts advertising)

This requires `ble_telemetry.c` to include `ui_manager.h`. **There is an include dependency to
consider:** `ui_manager.h` already includes `sensor_hub.h` (line 5). `sensor_hub.h` does not
include `ble_telemetry.h`. `ble_telemetry.c` already includes `sensor_hub.h` (via `ble_telemetry.h`).
Adding `#include "ui_manager.h"` to `ble_telemetry.c` creates no circular include.

Additionally, `ble_gap_event_cb()` runs in the NimBLE host task context, not in the LVGL task.
Calling `ui_update_ble_status()` from there is safe because `ui_update_ble_status()` already
acquires `lvgl_mux` (line 598) before touching any LVGL object — and once the `main.c`
concurrency fix is applied, the mutex will also protect `lv_timer_handler()`.

---

## 3. LVGL Memory Verification

### 3.1 Configured Pool Size

The following settings are confirmed in `sdkconfig`:

```
sdkconfig:2791  # CONFIG_LV_MEM_CUSTOM is not set
sdkconfig:2792  CONFIG_LV_MEM_SIZE_KILOBYTES=32
sdkconfig:2793  CONFIG_LV_MEM_ADDR=0x0
```

**The reported 32 KB limit is accurate and verified.**

### 3.2 How the Value Reaches LVGL

The resolution chain in the LVGL source:

1. `sdkconfig` sets `CONFIG_LV_MEM_SIZE_KILOBYTES=32`.
2. `lv_conf_kconfig.h:40-42` computes:
   `#define CONFIG_LV_MEM_SIZE (CONFIG_LV_MEM_SIZE_KILOBYTES * 1024U)` = 32,768 bytes.
3. `lv_conf_internal.h:126-131` resolves:
   ```c
   #ifndef LV_MEM_SIZE
       #ifdef CONFIG_LV_MEM_SIZE
           #define LV_MEM_SIZE CONFIG_LV_MEM_SIZE   // <- takes the 32 KB value
       #else
           #define LV_MEM_SIZE (48U * 1024U)          // <- fallback 48 KB, not used
       #endif
   #endif
   ```

The effective `LV_MEM_SIZE` at compile time is **32,768 bytes**.

### 3.3 Custom Allocation

`CONFIG_LV_MEM_CUSTOM` is unset (`sdkconfig:2791`). LVGL uses its built-in allocator, which
manages a statically allocated internal heap of exactly `LV_MEM_SIZE` bytes. This internal
heap is **separate** from the FreeRTOS heap and from SPIRAM — it is a fixed-size global array
in internal SRAM allocated at link time.

The draw buffers (`buf1`, `buf2`) are allocated via `heap_caps_malloc(..., MALLOC_CAP_DMA |
MALLOC_CAP_INTERNAL)` at `ui_manager.c:483-484` — these come from the FreeRTOS heap, **not**
from the 32 KB LVGL pool. Each buffer is `368 * 44 * 2 = 32,384 bytes`.

### 3.4 Evidence for Increasing to 64 KB

**Current evidence supporting an increase:**

The existing four screens are already allocated and their allocations consume space from the 32 KB
pool. The assessment report identified those as Dashboard + 3 diagnostic screens. Adding a launcher
screen with 6 tiles, an SOS screen, and icon assets would add new `lv_obj_t` allocations, style
descriptors, and label buffers — all drawn from the same 32 KB pool.

LVGL's internal heap is also used for animation buffers, timer descriptors, and gradient caches.
The current configuration has `CONFIG_LV_GRADIENT_MAX_STOPS=2`, `CONFIG_LV_MEM_BUF_MAX_NUM=16`,
and `CONFIG_LV_LAYER_SIMPLE_BUF_SIZE=24576` (24 KB).

> [!WARNING]
> `CONFIG_LV_LAYER_SIMPLE_BUF_SIZE=24576` (24 KB) is itself a buffer within the LVGL internal
> pool. If this is allocated from the same 32 KB `LV_MEM_SIZE` pool, it would leave only ~8 KB
> for all screen objects and widgets combined. This requires further verification of whether
> `LV_LAYER_SIMPLE_BUF_SIZE` is drawn from `LV_MEM_SIZE` or from the FreeRTOS heap. This is
> an **unresolved question** — the source code for `lv_draw_layer.c` was not inspected here.

**Trade-offs of increasing `LV_MEM_SIZE` to 64 KB:**

- The pool is a statically allocated array in internal SRAM. Increasing it from 32 KB to 64 KB
  uses an additional 32 KB of internal SRAM permanently.
- The ESP32-S3 has 512 KB internal SRAM total. Other consumers: FreeRTOS stacks (main=8KB,
  sensor=3KB, imu_monitor=3KB, lvgl_tick=2KB, nimble=4KB, plus FreeRTOS kernel overhead),
  draw buffers (2 × 32 KB = 64 KB already reserved with `MALLOC_CAP_INTERNAL`),
  `SPIRAM_MALLOC_RESERVE_INTERNAL=32768` (32 KB reserved for internal-only allocations).
- SPIRAM is enabled (`CONFIG_SPIRAM_USE_MALLOC=y`) and large allocations (≥ 16 KB by
  `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=16384`) automatically route to PSRAM. The LVGL pool
  is a static array fixed in internal SRAM regardless of this setting.
- **Conclusion:** A 64 KB pool is plausible given available internal SRAM, but the exact
  remaining headroom cannot be determined without a build map file. The increase should be
  made only if a memory usage log or `lv_mem_monitor()` output shows the current pool
  approaching saturation during normal operation.

**Alternative worth considering:** Enabling `CONFIG_LV_MEM_CUSTOM=y` and redirecting to
`heap_caps_malloc(..., MALLOC_CAP_SPIRAM)` would draw LVGL object allocations from the 8 MB
PSRAM rather than internal SRAM. The trade-off is slower allocation and slightly increased
latency for style computations, but it eliminates the internal SRAM constraint entirely.

**Recommended action before any pool change:** Enable `CONFIG_LV_USE_MEM_MONITOR=y` in sdkconfig
and read the peak usage log after a full boot + screen navigation cycle. This provides direct
evidence rather than theoretical estimation.

---

## 4. MAX30102 FIFO Verification

### 4.1 Configured Sample Rate

`max30102_init()` at `sensor_hub.c:69` writes `{MAX30102_REG_SPO2_CFG, 0x27}` to the SPO2
configuration register (`REG_SPO2_CFG = 0x0A`).

Decoding `0x27 = 0b00100111`:
- Bits [6:5] `ADC_RGE`: `01` = 4096 nA full-scale
- Bits [4:2] `SR_SEL`: `001` = **100 Hz sample rate** (MAX30102 datasheet Table 10)
- Bits [1:0] `LED_PW`: `11` = 18-bit ADC resolution / 411 µs pulse width

**Verified: The sensor is configured at 100 Hz.** At this rate it produces 100 sample pairs per second.

### 4.2 FIFO Reading Frequency

`max30102_read_fifo()` is called at `sensor_hub.c:233` inside the condition:
```c
if (tick_counter % 10 == 0) {  // every 10 ticks × 20 ms = 200 ms period
    max30102_read_fifo(...);
```

**Verified: FIFO is read once every ~200 ms.**

### 4.3 Number of Samples Read Per Call

`max30102_read_fifo()` at `sensor_hub.c:127-137`:
```c
uint8_t reg = MAX30102_REG_FIFO_DATA;  // register 0x07
uint8_t rx[6] = {0};
esp_err_t err = i2c_master_transmit_receive(g_max30102_dev, &reg, 1, rx, 6, ...);
```

A single I2C transaction reads **6 bytes from `REG_FIFO_DATA`**. The MAX30102 stores each
sample as 3 bytes per channel (RED and IR), so 6 bytes = **one sample pair**.

**Verified: Only 1 sample pair is read per call.**

### 4.4 FIFO Pointer and Overflow Handling

**Initialization:** During `max30102_init()`, the FIFO write pointer (`0x04`), overflow counter
(`0x05`), and read pointer (`0x06`) are all written to `0x00` to clear the FIFO (`sensor_hub.c:59-64`).
This is a one-time initialisation clear.

**At runtime:** `max30102_read_fifo()` reads directly from `REG_FIFO_DATA` (`0x07`) via
a single I2C transaction. There is no code that:
- Reads the FIFO write pointer (`0x04`) to check how many samples are available
- Reads the overflow counter (`0x05`) to detect FIFO saturation
- Updates or checks the FIFO read pointer (`0x06`)
- Loops to drain multiple samples

When `REG_FIFO_DATA` is read, the MAX30102 hardware auto-advances the read pointer by one
sample. All unread samples remain in the FIFO. At 100 Hz with reads at ~200 ms intervals,
**20 new samples accumulate between reads**. The MAX30102 FIFO holds 32 samples. After
32 / (100 - 5) ≈ 3.2 seconds at rest (or sooner with the 1 sample per read drain), the
FIFO will be full and new samples will be lost with the overflow counter incrementing.

### 4.5 How Samples Reach the UI and BLE

After `max30102_read_fifo()`, the single most-recently-read RED and IR values are stored in
`g_latest_readings.red_cnt` and `g_latest_readings.ir_cnt` (`sensor_hub.c:233`). They are
immediately dispatched to:
- `ui_update_sensor_readings()` (line 234): updates `lbl_ppg_red_val` and `lbl_ppg_ir_val`
  labels only if `scr_ppg` is the active screen.
- `ble_telemetry_notify_readings()` (line 235): sends the 20-byte telemetry packet.

Both receive the single most-recently-read sample from the FIFO head. No averaging or buffering
of the 20 accumulated samples is performed.

### 4.6 FIFO-Overflow Conclusion Assessment

The previous assessment report's conclusion is **supported by the code** with one qualification:

- **Verified from code:** 100 Hz sensor rate + 5 Hz drain rate (1 sample per 200 ms read) =
  net accumulation of 19 samples per 200 ms interval. The 32-sample FIFO saturates in
  approximately `32 / 19 × 0.2 s ≈ 0.34 s` between drains if no samples were read — but
  since 1 sample is drained per read, the net accumulation is `(100 - 5) samples/s × t = 32`,
  giving saturation at `t ≈ 0.34 s` per cycle. The previous report's stated 3.2 s figure
  appears to overestimate; the correct bound is roughly **0.34 s to first overflow**, repeating.
  The discrepancy in the previous report is likely because it used 20 samples/200 ms (arrival)
  vs 1 sample/200 ms (drain) = net 19 samples per 200 ms, reaching 32 samples in ~336 ms.
- **Not verified from logs:** No actual overflow counter reads or UART log captures exist to
  confirm hardware overflow has been observed. The conclusion is based purely on code analysis
  and MAX30102 datasheet timing.

**Smallest next investigation:** Add a read of `REG_FIFO_OV_COUNTER` (`0x05`) at each
`max30102_read_fifo()` call and log the value. If it is non-zero, overflow has occurred.
This is a diagnostic-only change that does not modify data flow. Alternatively, read the
FIFO write pointer to compute how many samples to drain and loop accordingly — but this
is a larger change that should be approved separately.

---

## 5. Prioritized Findings

### Confirmed Defects

| # | Finding | Evidence | Confidence | Risk if Unresolved | Recommended Next Action |
|---|---|---|---|---|---|
| **D1** | `lv_timer_handler()` called without mutex in `main.c` | `main.c:45` vs `ui_manager.c:520-526`; no mutex on main-task side | **High** | LVGL object corruption or crash on concurrent sensor update; intermittent, harder to debug on hardware | Replace `lv_timer_handler()` with `ui_manager_task_handler()` at `main.c:45` |
| **D2** | `BLE_UI_STATE_CONNECTED` never reached in UI | `ble_telemetry.c:133-151` has no `ui_update_ble_status()` calls; only `ui_manager.c:174,177,510` exist | **High** | Dashboard always shows "BLE: ADV..." during an active BLE connection; visually misleading | Add `ui_update_ble_status()` calls in `ble_gap_event_cb()` for CONNECT and DISCONNECT events |

### Potential Improvements / Risks

| # | Finding | Evidence | Confidence | Risk if Unresolved | Recommended Next Action |
|---|---|---|---|---|---|
| **P1** | MAX30102 FIFO accumulates ~19 samples per 200 ms, overflowing every ~336 ms | `sensor_hub.c:69` (100 Hz rate), `sensor_hub.c:232-233` (200 ms read period), 6-byte single-pair read | **High** (code), **Low** (hardware confirmed) | Stale or non-sequential PPG data; overflow counter increments silently; future HR/SpO₂ algorithm impossible without drain fix | Add `REG_FIFO_OV_COUNTER` read to diagnose; then design a batch-drain loop as a separate approved phase |
| **P2** | LVGL pool is 32 KB; adding launcher + SOS screens may saturate it | `sdkconfig:2792` + `lv_conf_internal.h:126-131`; `CONFIG_LV_LAYER_SIMPLE_BUF_SIZE=24576` unclear source | **Medium** | LVGL allocation failure at boot when new screens are created | Enable `LV_USE_MEM_MONITOR` in sdkconfig and collect peak-usage log before any UI expansion |
| **P3** | `CONFIG_LV_LAYER_SIMPLE_BUF_SIZE=24576` allocation source unverified | `sdkconfig` sets value; `lv_draw_layer.c` not inspected | **Low** (unresolved) | If drawn from the 32 KB LVGL pool, only ~8 KB remains for all objects | Inspect `lv_draw_layer.c` in `managed_components/lvgl__lvgl` to verify allocation source |
| **P4** | `ble_toggle_btn_cb` uses binary state test (`!= STOPPED`) rather than three-way | `ui_manager.c:172`; no `BLE_UI_STATE_CONNECTED` branch | **Medium** | Once D2 is fixed, button tapping during CONNECTED state will still correctly trigger stop, but button label will show "STOP TELEMETRY" instead of "DISCONNECT" until D2 is resolved | Fix D2 first; button logic then naturally sees CONNECTED state and label will read "DISCONNECT" per `ui_update_ble_status:633` |

---

## 6. Files That Would Need Changes in a Future Approved Phase

| File | Reason | Task |
|---|---|---|
| `main/main.c` | Replace `lv_timer_handler()` (line 45) with `ui_manager_task_handler()` | D1 concurrency fix |
| `main/ble_telemetry.c` | Add `#include "ui_manager.h"` and two `ui_update_ble_status()` calls in `ble_gap_event_cb()` | D2 BLE state sync |
| `sdkconfig` | Optionally enable `CONFIG_LV_USE_MEM_MONITOR=y` for diagnostics; optionally increase `CONFIG_LV_MEM_SIZE_KILOBYTES` to 64 after evidence | P2 memory verification |
| `main/sensor_hub.c` | Add overflow counter read for diagnostics; later implement FIFO batch drain loop | P1 FIFO investigation |

No other active source files require changes for Phase 1 fixes.

---

*Report complete. Awaiting explicit approval before any implementation.*
