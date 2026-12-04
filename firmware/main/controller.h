#pragma once
#include "control_model.h"
#include "esp_err.h"

typedef enum {
    CONTROL_OK, CONTROL_DUPLICATE, CONTROL_BUSY, CONTROL_NOT_READY,
    CONTROL_LOW_BATTERY, CONTROL_ADC_UNAVAILABLE, CONTROL_INVALID,
    CONTROL_FAULT, CONTROL_NOT_FOUND,
} control_result_t;
typedef enum { MAINT_NONE, MAINT_CONFIG, MAINT_NETWORK, MAINT_TOKEN, MAINT_REBOOT, MAINT_OTA } maintenance_t;
typedef struct {
    bool ready, operation_active, ota_active, cutoff_tripped;
    maintenance_t maintenance;
    bool has_last_operation;
    operation_record_t last_operation;
    int64_t worker_alive_us;
} controller_snapshot_t;

esp_err_t controller_init(void);
void controller_set_ready(bool ready);
void controller_get_snapshot(controller_snapshot_t *snapshot);
control_result_t controller_trigger(const char *request_id, operation_record_t *record);
control_result_t controller_get_operation(const char *id, operation_record_t *record);
control_result_t controller_get_request(const char *id, operation_record_t *record);
control_result_t controller_begin_maintenance(maintenance_t kind);
void controller_end_maintenance(maintenance_t kind);
const char *controller_result_name(control_result_t result);
