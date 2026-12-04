#include "controller.h"
#include <string.h>
#include "board.h"
#include "store.h"
#include "esp_attr.h"
#include "esp_random.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#if !CONFIG_GPIO_CTRL_FUNC_IN_IRAM || !CONFIG_ESP_TIMER_SUPPORTS_ISR_DISPATCH_METHOD
#error "Coil cutoff requires GPIO IRAM and esp_timer ISR dispatch enabled"
#endif

static SemaphoreHandle_t s_lock;
static TaskHandle_t s_task;
static esp_timer_handle_t s_cutoff;
static portMUX_TYPE s_actuator_lock = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_armed, s_cutoff_tripped;
static bool s_ready;
static maintenance_t s_maintenance;
static operation_history_t s_history;
static int s_active = -1, s_last = -1;
static int64_t s_worker_alive;
static uint64_t s_total_on_us, s_on_started_us;

static void IRAM_ATTR cutoff_isr(void *unused)
{
    (void)unused;
    portENTER_CRITICAL_ISR(&s_actuator_lock);
    if (s_armed) {
        board_set_coil(false);
        s_armed = false;
        s_cutoff_tripped = true;
    }
    portEXIT_CRITICAL_ISR(&s_actuator_lock);
}

static void coil_off(void)
{
    portENTER_CRITICAL(&s_actuator_lock);
    s_armed = false;
    bool was_on = board_coil_is_enabled();
    board_set_coil(false);
    if (was_on) s_total_on_us += (uint64_t)esp_timer_get_time() - s_on_started_us;
    portEXIT_CRITICAL(&s_actuator_lock);
    esp_timer_stop(s_cutoff);
}

static bool coil_on(void)
{
    portENTER_CRITICAL(&s_actuator_lock);
    bool allowed = !s_cutoff_tripped;
    uint64_t budget = model_pulse_budget_us(s_total_on_us);
    if (!budget) { s_cutoff_tripped = true; allowed = false; }
    s_armed = allowed;
    portEXIT_CRITICAL(&s_actuator_lock);
    if (!allowed) return false;
    if (esp_timer_start_once(s_cutoff, budget) != ESP_OK) {
        coil_off(); return false;
    }
    portENTER_CRITICAL(&s_actuator_lock);
    allowed = s_armed && !s_cutoff_tripped;
    if (allowed) {
        s_on_started_us = (uint64_t)esp_timer_get_time();
        board_set_coil(true);
    }
    portEXIT_CRITICAL(&s_actuator_lock);
    return allowed;
}

static control_result_t battery_guard(int minimum)
{
    board_snapshot_t board;
    board_get_snapshot(&board);
    int64_t now = esp_timer_get_time();
    if (!board.adc_calibrated || !board.battery_valid ||
        now - board.battery_sample_us > APP_SAMPLE_MAX_AGE_MS * 1000LL ||
        now - board.monitor_alive_us > 1000000) return CONTROL_ADC_UNAVAILABLE;
    return board.battery_mv < minimum ? CONTROL_LOW_BATTERY : CONTROL_OK;
}

static void action_task(void *unused)
{
    (void)unused;
    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    for (;;) {
        esp_task_wdt_reset();
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_worker_alive = esp_timer_get_time();
        xSemaphoreGive(s_lock);
        if (!ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100))) continue;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        int index = s_active;
        action_sequence_t sequence = {0};
        bool started = index >= 0 && s_history.records[index].state == OP_ACCEPTED &&
            model_sequence_start(&sequence, &s_history.records[index].times,
                                 (uint64_t)(esp_timer_get_time() / 1000));
        if (started) s_history.records[index].started_ms = sequence.started_ms;
        xSemaphoreGive(s_lock);
        if (index < 0) continue;
        if (!started) model_sequence_fail(&sequence, OP_ERROR_INTERNAL);
        portENTER_CRITICAL(&s_actuator_lock);
        s_total_on_us = 0;
        portEXIT_CRITICAL(&s_actuator_lock);
        while (model_state_active(sequence.state)) {
            esp_task_wdt_reset();
            control_result_t health = battery_guard(APP_ACTION_MIN_BATTERY_MV);
            if (s_cutoff_tripped) model_sequence_fail(&sequence, OP_ERROR_SAFETY_TIMEOUT);
            else if (health != CONTROL_OK)
                model_sequence_fail(&sequence, health == CONTROL_LOW_BATTERY ? OP_ERROR_LOW_BATTERY : OP_ERROR_ADC);
            else model_sequence_step(&sequence, (uint64_t)(esp_timer_get_time() / 1000));
            bool desired = model_sequence_coil_on(&sequence);
            if (!desired) coil_off();
            else if (!board_coil_is_enabled() && !coil_on())
                model_sequence_fail(&sequence, s_cutoff_tripped ? OP_ERROR_SAFETY_TIMEOUT : OP_ERROR_INTERNAL);
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_worker_alive = esp_timer_get_time();
            s_history.records[index].state = sequence.state;
            s_history.records[index].error = sequence.error;
            xSemaphoreGive(s_lock);
            if (model_state_active(sequence.state)) vTaskDelay(pdMS_TO_TICKS(10));
        }
        coil_off();
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_history.records[index].state = sequence.state;
        s_history.records[index].error = sequence.error;
        s_history.records[index].ended_ms = (uint64_t)(esp_timer_get_time() / 1000);
        s_active = -1;
        xSemaphoreGive(s_lock);
    }
}

esp_err_t controller_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;
    /* This nonce is identity, not an authentication secret. Token waits for RF entropy. */
    model_history_init(&s_history, esp_random());
    const esp_timer_create_args_t timer = {
        .callback = cutoff_isr, .dispatch_method = ESP_TIMER_ISR, .name = "coil_cutoff",
    };
    esp_err_t err = esp_timer_create(&timer, &s_cutoff);
    if (err != ESP_OK) return err;
    return xTaskCreate(action_task, "coil_action", 4096, NULL, 10, &s_task) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void controller_set_ready(bool ready)
{
    xSemaphoreTake(s_lock, portMAX_DELAY); s_ready = ready; xSemaphoreGive(s_lock);
}

void controller_get_snapshot(controller_snapshot_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = (controller_snapshot_t){.ready = s_ready, .operation_active = s_active >= 0,
        .ota_active = s_maintenance == MAINT_OTA, .cutoff_tripped = s_cutoff_tripped,
        .maintenance = s_maintenance, .has_last_operation = s_last >= 0, .worker_alive_us = s_worker_alive};
    if (s_last >= 0) out->last_operation = s_history.records[s_last];
    xSemaphoreGive(s_lock);
}

control_result_t controller_trigger(const char *id, operation_record_t *record)
{
    if (!model_request_id_valid(id)) return CONTROL_INVALID;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int index = model_find_request(&s_history, id);
    control_result_t result;
    if (index >= 0) {
        *record = s_history.records[index]; result = CONTROL_DUPLICATE;
    } else if (s_active >= 0 || s_maintenance != MAINT_NONE) result = CONTROL_BUSY;
    else if (!s_ready) result = CONTROL_NOT_READY;
    else if (s_cutoff_tripped) result = CONTROL_FAULT;
    else if ((result = battery_guard(APP_ACTION_MIN_BATTERY_MV)) == CONTROL_OK) {
        action_times_t times;
        store_get_times(&times);
        history_result_t reserved = model_reserve_operation(&s_history, id, &times,
            (uint64_t)(esp_timer_get_time() / 1000), &index);
        if (reserved == HISTORY_NEW) {
            s_active = s_last = index;
            *record = s_history.records[index];
            xTaskNotifyGive(s_task); /* One reserved active slot; never a waiting action queue. */
        } else result = CONTROL_INVALID;
    }
    xSemaphoreGive(s_lock);
    return result;
}

control_result_t controller_get_operation(const char *id, operation_record_t *record)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int index = model_find_operation(&s_history, id);
    if (index >= 0) *record = s_history.records[index];
    xSemaphoreGive(s_lock);
    return index >= 0 ? CONTROL_OK : CONTROL_NOT_FOUND;
}

control_result_t controller_get_request(const char *id, operation_record_t *record)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int index = model_find_request(&s_history, id);
    if (index >= 0) *record = s_history.records[index];
    xSemaphoreGive(s_lock);
    return index >= 0 ? CONTROL_OK : CONTROL_NOT_FOUND;
}

control_result_t controller_begin_maintenance(maintenance_t kind)
{
    if (kind == MAINT_NONE) return CONTROL_INVALID;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    control_result_t result = CONTROL_OK;
    if (s_active >= 0 || s_maintenance != MAINT_NONE) result = CONTROL_BUSY;
    else if (kind == MAINT_OTA && !s_ready) result = CONTROL_NOT_READY;
    else if (kind == MAINT_OTA && s_cutoff_tripped) result = CONTROL_FAULT;
    else if (kind == MAINT_OTA) result = battery_guard(APP_OTA_MIN_BATTERY_MV);
    if (result == CONTROL_OK) { s_maintenance = kind; coil_off(); }
    xSemaphoreGive(s_lock);
    return result;
}

void controller_end_maintenance(maintenance_t kind)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_maintenance == kind) s_maintenance = MAINT_NONE;
    xSemaphoreGive(s_lock);
}

const char *controller_result_name(control_result_t result)
{
    static const char *const names[] = {"ok", "duplicate", "device_busy", "not_ready", "low_battery",
        "adc_unavailable", "invalid_parameter", "safety_fault", "operation_not_found"};
    return result >= CONTROL_OK && result <= CONTROL_NOT_FOUND ? names[result] : "internal_error";
}
