#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app_limits.h"

typedef struct { uint32_t short_press_ms, release_ms, long_press_ms; } action_times_t;
typedef enum {
    OP_NONE, OP_ACCEPTED, OP_SHORT_PRESS, OP_RELEASE, OP_LONG_PRESS,
    OP_COMPLETED, OP_FAILED,
} operation_state_t;
typedef enum {
    OP_ERROR_NONE, OP_ERROR_ADC, OP_ERROR_LOW_BATTERY, OP_ERROR_SAFETY_TIMEOUT,
    OP_ERROR_SCHEDULER_LATE, OP_ERROR_INTERNAL,
} operation_error_t;
typedef struct {
    operation_state_t state;
    operation_error_t error;
    action_times_t times;
    uint64_t started_ms, deadline_ms;
} action_sequence_t;
typedef struct {
    char request_id[APP_REQUEST_ID_MAX + 1];
    char operation_id[18];
    action_times_t times;
    operation_state_t state;
    operation_error_t error;
    uint64_t accepted_ms, started_ms, ended_ms;
} operation_record_t;
typedef struct {
    operation_record_t records[APP_OPERATION_CAPACITY];
    uint32_t boot_nonce, counter;
    size_t next_slot;
} operation_history_t;
typedef enum { HISTORY_NEW, HISTORY_DUPLICATE, HISTORY_BUSY, HISTORY_INVALID } history_result_t;

bool model_times_valid(const action_times_t *times);
uint64_t model_pulse_budget_us(uint64_t used_on_us);
bool model_request_id_valid(const char *request_id);
bool model_state_active(operation_state_t state);
const char *model_state_name(operation_state_t state);
const char *model_error_name(operation_error_t error);
bool model_sequence_start(action_sequence_t *sequence, const action_times_t *times, uint64_t now_ms);
void model_sequence_step(action_sequence_t *sequence, uint64_t now_ms);
void model_sequence_fail(action_sequence_t *sequence, operation_error_t error);
bool model_sequence_coil_on(const action_sequence_t *sequence);
void model_history_init(operation_history_t *history, uint32_t boot_nonce);
int model_find_request(const operation_history_t *history, const char *id);
int model_find_operation(const operation_history_t *history, const char *id);
history_result_t model_reserve_operation(operation_history_t *history, const char *id,
                                       const action_times_t *times, uint64_t now_ms, int *index);
/* IPv4 values use host-independent big-endian numeric notation (a<<24|b<<16|c<<8|d). */
bool model_parse_ipv4(const char *text, uint32_t *address);
bool model_ipv4_subnets_overlap(uint32_t ip_a, uint32_t mask_a, uint32_t ip_b, uint32_t mask_b);
bool model_network_addresses_valid(uint32_t ip, uint32_t mask, uint32_t gateway, uint32_t dns);
