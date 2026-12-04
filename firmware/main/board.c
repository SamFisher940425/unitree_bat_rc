#include "board.h"
#include "driver/gpio.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "board_config.h"

static const char *TAG = "board";
static portMUX_TYPE s_data_lock = portMUX_INITIALIZER_UNLOCKED;
static board_snapshot_t s_data;
static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_calibration;
static volatile uint32_t s_coil_command;
static void (*s_key_handler)(void);

void IRAM_ATTR board_set_coil(bool enabled)
{
    gpio_set_level(BOARD_COIL_EN_GPIO,
                   enabled ? BOARD_COIL_ACTIVE_LEVEL : BOARD_COIL_INACTIVE_LEVEL);
    s_coil_command = enabled;
}

bool board_coil_is_enabled(void) { return s_coil_command != 0; }
void board_shutdown(void) { board_set_coil(false); }

void board_get_snapshot(board_snapshot_t *snapshot)
{
    portENTER_CRITICAL(&s_data_lock);
    *snapshot = s_data;
    portEXIT_CRITICAL(&s_data_lock);
}

void board_set_key_handler(void (*handler)(void))
{
    portENTER_CRITICAL(&s_data_lock);
    s_key_handler = handler;
    portEXIT_CRITICAL(&s_data_lock);
}

static esp_err_t initialize_adc(void)
{
    const adc_oneshot_unit_init_cfg_t unit = {.unit_id = ADC_UNIT_1};
    esp_err_t err = adc_oneshot_new_unit(&unit, &s_adc);
    if (err != ESP_OK) return err;
    const adc_oneshot_chan_cfg_t channel = {
        .atten = BOARD_BATTERY_ADC_ATTEN, .bitwidth = BOARD_BATTERY_ADC_BITWIDTH,
    };
    err = adc_oneshot_config_channel(s_adc, BOARD_BATTERY_ADC_CHANNEL, &channel);
    if (err != ESP_OK) return err;
    err = ESP_ERR_NOT_SUPPORTED;
#if ADC_CALI_SCHEME_CURVE_FITTING_SUPPORTED
    const adc_cali_curve_fitting_config_t curve = {
        .unit_id = ADC_UNIT_1, .chan = BOARD_BATTERY_ADC_CHANNEL,
        .atten = BOARD_BATTERY_ADC_ATTEN, .bitwidth = BOARD_BATTERY_ADC_BITWIDTH,
    };
    err = adc_cali_create_scheme_curve_fitting(&curve, &s_calibration);
#endif
#if ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
    if (err != ESP_OK) {
        const adc_cali_line_fitting_config_t line = {
            .unit_id = ADC_UNIT_1, .atten = BOARD_BATTERY_ADC_ATTEN,
            .bitwidth = BOARD_BATTERY_ADC_BITWIDTH,
        };
        err = adc_cali_create_scheme_line_fitting(&line, &s_calibration);
    }
#endif
    return err;
}

static void sample_battery(int64_t now)
{
    int64_t total_mv = 0, total_raw = 0;
    unsigned good = 0, full_scale = 0;
    if (s_calibration) {
        for (unsigned i = 0; i < 16; ++i) {
            int raw, millivolts;
            if (adc_oneshot_read(s_adc, BOARD_BATTERY_ADC_CHANNEL, &raw) == ESP_OK &&
                adc_cali_raw_to_voltage(s_calibration, raw, &millivolts) == ESP_OK) {
                total_mv += millivolts;
                total_raw += raw;
                ++good;
                if (raw >= (int)BOARD_BATTERY_ADC_MAX_RAW) ++full_scale;
            }
        }
    }
    int battery_mv = 0;
    if (good >= 8) {
        battery_mv = (int)((total_mv * (BOARD_BATTERY_DIVIDER_TOP_OHM +
                           BOARD_BATTERY_DIVIDER_BOTTOM_OHM)) /
                          ((int64_t)good * BOARD_BATTERY_DIVIDER_BOTTOM_OHM));
    }
    portENTER_CRITICAL(&s_data_lock);
    s_data.battery_mv = battery_mv;
    s_data.adc_raw = good ? (int)(total_raw / good) : 0;
    s_data.adc_pin_mv = good ? (int)(total_mv / good) : 0;
    s_data.adc_good_samples = good;
    s_data.adc_full_scale_samples = full_scale;
    /* Validity describes acquisition health, not a lithium-cell voltage window.
       Keep the measured value; controller/OTA guards enforce undervoltage only. */
    s_data.battery_valid = good >= 8;
    s_data.battery_sample_us = now;
    portEXIT_CRITICAL(&s_data_lock);
}

static void monitor_task(void *unused)
{
    (void)unused;
    int candidate_vbus = gpio_get_level(BOARD_VBUS_DETECT_GPIO);
    int candidate_key = gpio_get_level(BOARD_CONFIG_KEY_GPIO);
    int stable_key = !BOARD_CONFIG_KEY_ACTIVE_LEVEL;
    int64_t vbus_since = esp_timer_get_time(), key_since = vbus_since;
    int64_t pressed_since = 0, next_adc = 0;
    bool key_reported = false;
    for (;;) {
        int64_t now = esp_timer_get_time();
        int vbus = gpio_get_level(BOARD_VBUS_DETECT_GPIO);
        int key = gpio_get_level(BOARD_CONFIG_KEY_GPIO);
        if (vbus != candidate_vbus) { candidate_vbus = vbus; vbus_since = now; }
        if (key != candidate_key) { candidate_key = key; key_since = now; }
        if (key != stable_key && now - key_since >= 30000) {
            stable_key = key;
            pressed_since = key == BOARD_CONFIG_KEY_ACTIVE_LEVEL ? now : 0;
            key_reported = false;
        }
        void (*handler)(void) = NULL;
        portENTER_CRITICAL(&s_data_lock);
        s_data.vbus_input_level = vbus;
        s_data.config_key_input_level = key;
        s_data.coil_output_level = gpio_get_level(BOARD_COIL_EN_GPIO);
        if (now - vbus_since >= 200000) {
            s_data.vbus_valid = true;
            s_data.vbus_present = candidate_vbus == BOARD_VBUS_ACTIVE_LEVEL;
        }
        s_data.config_key_pressed = stable_key == BOARD_CONFIG_KEY_ACTIVE_LEVEL;
        s_data.monitor_alive_us = now;
        if (pressed_since && !key_reported && now - pressed_since >= 3000000) {
            key_reported = true;
            handler = s_key_handler;
        }
        portEXIT_CRITICAL(&s_data_lock);
        if (handler) handler();
        if (now >= next_adc) {
            sample_battery(now);
            next_adc = now + 1000000;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

esp_err_t board_init(void)
{
    esp_err_t err = gpio_set_level(BOARD_COIL_EN_GPIO, BOARD_COIL_INACTIVE_LEVEL);
    if (err != ESP_OK) return err;
    const gpio_config_t coil = {
        .pin_bit_mask = UINT64_C(1) << BOARD_COIL_EN_GPIO,
        .mode = GPIO_MODE_INPUT_OUTPUT, .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .pull_up_en = GPIO_PULLUP_DISABLE, .intr_type = GPIO_INTR_DISABLE,
    };
    if ((err = gpio_config(&coil)) != ESP_OK) return err;
    board_set_coil(false);
    const gpio_config_t inputs = {
        .pin_bit_mask = (UINT64_C(1) << BOARD_VBUS_DETECT_GPIO) |
                        (UINT64_C(1) << BOARD_CONFIG_KEY_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = BOARD_DIGITAL_INPUT_PULLUP ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE, .intr_type = GPIO_INTR_DISABLE,
    };
    if ((err = gpio_config(&inputs)) != ESP_OK) return err;
    if ((err = esp_register_shutdown_handler(board_shutdown)) != ESP_OK) return err;
    err = initialize_adc();
    s_data.adc_calibrated = err == ESP_OK;
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Calibrated ADC unavailable: %s; control must remain inhibited",
                 esp_err_to_name(err));
    }
    if (xTaskCreate(monitor_task, "board_monitor", 4096, NULL, 5, NULL) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
