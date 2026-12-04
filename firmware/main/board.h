#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    int battery_mv;
    bool battery_valid; /* Enough calibrated samples, independent of voltage. */
    bool adc_calibrated;
    int adc_raw;
    int adc_pin_mv;
    unsigned adc_good_samples;
    unsigned adc_full_scale_samples; /* Observation only; never a control guard. */
    int64_t battery_sample_us;
    bool vbus_valid;
    bool vbus_present;
    bool config_key_pressed;
    int vbus_input_level;
    int config_key_input_level;
    int coil_output_level;
    int64_t monitor_alive_us;
} board_snapshot_t;

esp_err_t board_init(void);
void board_get_snapshot(board_snapshot_t *snapshot);
void board_set_key_handler(void (*handler)(void));
/* Only the controller may enable the coil. Cutoff ISR requires GPIO IRAM config. */
void board_set_coil(bool enabled);
bool board_coil_is_enabled(void);
void board_shutdown(void);
