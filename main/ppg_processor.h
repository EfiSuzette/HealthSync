#ifndef PPG_PROCESSOR_H
#define PPG_PROCESSOR_H

#include <stdint.h>
#include <stdbool.h>

typedef enum {
    PPG_SPO2_DIAG_WAITING = 0,
    PPG_SPO2_DIAG_ACCEPTED,
    PPG_SPO2_DIAG_CLIPPED,
    PPG_SPO2_DIAG_NO_DC,
    PPG_SPO2_DIAG_WEAK_PULSE,
    PPG_SPO2_DIAG_RATIO_RANGE,
    PPG_SPO2_DIAG_RESULT_RANGE,
    PPG_SPO2_DIAG_COLLECTING,
} ppg_spo2_diag_reason_t;

typedef struct {
    uint32_t red_dc;
    uint32_t ir_dc;
    uint32_t red_acdc_ppm;
    uint32_t ir_acdc_ppm;
    uint32_t ratio_x10000;
    uint32_t median_ratio_x10000;
    ppg_spo2_diag_reason_t reason;
} ppg_spo2_diagnostics_t;

typedef struct {
    uint16_t window_bpm_x10;
    uint16_t median_interval_samples_x10;
    uint8_t peak_count;
    uint8_t interval_count;
    uint8_t consistent_interval_count;
    uint8_t intervals[10];
} ppg_hr_diagnostics_t;

void ppg_processor_reset(void);

void ppg_processor_process_sample(
    uint32_t red_raw,
    uint32_t ir_raw);

void ppg_processor_get_hr(uint16_t *bpm, bool *valid);
void ppg_processor_get_spo2(uint8_t *percent, bool *valid);
void ppg_processor_check_timeouts(void);
void ppg_processor_get_spo2_diagnostics(ppg_spo2_diagnostics_t *diagnostics);
void ppg_processor_get_hr_diagnostics(ppg_hr_diagnostics_t *diagnostics);

#endif
