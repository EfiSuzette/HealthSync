#ifndef STEP_COUNTER_H
#define STEP_COUNTER_H

#include <stdint.h>
#include <stdbool.h>

typedef struct {
    uint32_t sequence;
    uint32_t peak_time_ms;
    float peak_g;
    float valley_g;
    float prominence_g;
    bool passed_threshold;
} step_counter_debug_t;

bool step_counter_get_debug_info(step_counter_debug_t *out);

/**
 * @brief Initialize or reset the step counter internal state.
 */
void step_counter_init(void);

/**
 * @brief Process a new 3-axis accelerometer sample.
 * 
 * @param ax Accelerometer X reading in g
 * @param ay Accelerometer Y reading in g
 * @param az Accelerometer Z reading in g
 * @return true if a new step was detected on this sample, false otherwise
 */
bool step_counter_process_sample(float ax, float ay, float az,
                                 float gx, float gy, float gz);

/**
 * @brief Get the current cumulative step count.
 */
uint32_t step_counter_get_count(void);

/**
 * @brief Reset the step count back to zero.
 */
void step_counter_reset_count(void);

#endif // STEP_COUNTER_H
