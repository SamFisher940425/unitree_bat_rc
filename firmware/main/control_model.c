#include "control_model.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

_Static_assert(APP_MAX_CONTINUOUS_ON_MS > APP_LONG_MAX_MS + APP_MAX_STEP_LAG_MS &&
               APP_MAX_CONTINUOUS_ON_MS > APP_SHORT_MAX_MS + APP_MAX_STEP_LAG_MS,
               "Continuous cutoff must allow a full pulse and permitted scheduling lag");
_Static_assert(APP_MAX_TOTAL_ON_MS > APP_SHORT_MAX_MS + APP_LONG_MAX_MS + 2U * APP_MAX_STEP_LAG_MS,
               "Cumulative cutoff must allow both pulses and permitted scheduling lag");
_Static_assert(APP_MAX_SEQUENCE_MS > APP_SHORT_MAX_MS + APP_RELEASE_MAX_MS + APP_LONG_MAX_MS +
               3U * APP_MAX_STEP_LAG_MS,
               "Sequence cutoff must allow all phases and permitted scheduling lag");

uint64_t model_pulse_budget_us(uint64_t used)
{
    uint64_t total = APP_MAX_TOTAL_ON_MS * 1000ULL;
    if (used >= total) return 0;
    uint64_t remaining = total - used;
    uint64_t continuous = APP_MAX_CONTINUOUS_ON_MS * 1000ULL;
    return remaining < continuous ? remaining : continuous;
}

bool model_times_valid(const action_times_t *t)
{
    return t && t->short_press_ms >= APP_SHORT_MIN_MS && t->short_press_ms <= APP_SHORT_MAX_MS &&
        t->release_ms >= APP_RELEASE_MIN_MS && t->release_ms <= APP_RELEASE_MAX_MS &&
        t->long_press_ms >= APP_LONG_MIN_MS && t->long_press_ms <= APP_LONG_MAX_MS &&
        (uint64_t)t->short_press_ms + t->long_press_ms <= APP_MAX_TOTAL_ON_MS &&
        (uint64_t)t->short_press_ms + t->release_ms + t->long_press_ms <= APP_MAX_SEQUENCE_MS;
}

bool model_request_id_valid(const char *id)
{
    if (!id) return false;
    size_t len = strlen(id);
    if (!len || len > APP_REQUEST_ID_MAX) return false;
    for (size_t i = 0; i < len; ++i) {
        char c = id[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')) return false;
    }
    return true;
}

bool model_state_active(operation_state_t state)
{
    return state >= OP_ACCEPTED && state <= OP_LONG_PRESS;
}

const char *model_state_name(operation_state_t state)
{
    static const char *const names[] = {"idle", "accepted", "short_press", "release", "long_press", "completed", "failed"};
    return state >= OP_NONE && state <= OP_FAILED ? names[state] : "unknown";
}

const char *model_error_name(operation_error_t error)
{
    static const char *const names[] = {"none", "adc_unavailable", "low_battery", "safety_timeout", "scheduler_late", "internal_error"};
    return error >= OP_ERROR_NONE && error <= OP_ERROR_INTERNAL ? names[error] : "internal_error";
}

bool model_sequence_start(action_sequence_t *s, const action_times_t *t, uint64_t now)
{
    if (!s || !model_times_valid(t) || model_state_active(s->state) ||
        now > UINT64_MAX - APP_MAX_SEQUENCE_MS) return false;
    *s = (action_sequence_t){.state = OP_SHORT_PRESS, .times = *t,
        .started_ms = now, .deadline_ms = now + t->short_press_ms};
    return true;
}

void model_sequence_fail(action_sequence_t *s, operation_error_t error)
{
    s->state = OP_FAILED;
    s->error = error;
}

void model_sequence_step(action_sequence_t *s, uint64_t now)
{
    if (!model_state_active(s->state)) return;
    if (now < s->started_ms || now - s->started_ms > APP_MAX_SEQUENCE_MS ||
        now > s->deadline_ms + APP_MAX_STEP_LAG_MS) {
        model_sequence_fail(s, OP_ERROR_SCHEDULER_LATE);
        return;
    }
    if (now < s->deadline_ms) return;
    switch (s->state) {
    case OP_SHORT_PRESS:
        s->state = OP_RELEASE; s->deadline_ms = now + s->times.release_ms; break;
    case OP_RELEASE:
        s->state = OP_LONG_PRESS; s->deadline_ms = now + s->times.long_press_ms; break;
    case OP_LONG_PRESS:
        s->state = OP_COMPLETED; break;
    default:
        model_sequence_fail(s, OP_ERROR_INTERNAL); break;
    }
}

bool model_sequence_coil_on(const action_sequence_t *s)
{
    return s->state == OP_SHORT_PRESS || s->state == OP_LONG_PRESS;
}

void model_history_init(operation_history_t *history, uint32_t boot_nonce)
{
    memset(history, 0, sizeof(*history));
    history->boot_nonce = boot_nonce;
}

int model_find_request(const operation_history_t *h, const char *id)
{
    for (size_t i = 0; i < APP_OPERATION_CAPACITY; ++i)
        if (h->records[i].state != OP_NONE && strcmp(h->records[i].request_id, id) == 0) return (int)i;
    return -1;
}

int model_find_operation(const operation_history_t *h, const char *id)
{
    for (size_t i = 0; i < APP_OPERATION_CAPACITY; ++i)
        if (h->records[i].state != OP_NONE && strcmp(h->records[i].operation_id, id) == 0) return (int)i;
    return -1;
}

history_result_t model_reserve_operation(operation_history_t *h, const char *id,
                                       const action_times_t *times, uint64_t now, int *index)
{
    if (!model_request_id_valid(id)) return HISTORY_INVALID;
    *index = model_find_request(h, id);
    if (*index >= 0) return HISTORY_DUPLICATE;
    for (size_t i = 0; i < APP_OPERATION_CAPACITY; ++i)
        if (model_state_active(h->records[i].state)) return HISTORY_BUSY;
    if (!model_times_valid(times) || h->counter == UINT32_MAX) return HISTORY_INVALID;
    *index = (int)h->next_slot;
    h->next_slot = (h->next_slot + 1) % APP_OPERATION_CAPACITY;
    operation_record_t *record = &h->records[*index];
    memset(record, 0, sizeof(*record));
    memcpy(record->request_id, id, strlen(id) + 1);
    snprintf(record->operation_id, sizeof(record->operation_id), "%08" PRIx32 "-%08" PRIx32,
             h->boot_nonce, ++h->counter);
    record->state = OP_ACCEPTED;
    record->times = *times;
    record->accepted_ms = now;
    return HISTORY_NEW;
}

bool model_parse_ipv4(const char *text, uint32_t *address)
{
    if (!text || !address) return false;
    uint32_t value = 0;
    for (unsigned field = 0; field < 4; ++field) {
        unsigned part = 0, digits = 0;
        while (*text >= '0' && *text <= '9') {
            part = part * 10 + (unsigned)(*text++ - '0');
            if (++digits > 3 || part > 255) return false;
        }
        if (!digits) return false;
        value = (value << 8) | part;
        if (field < 3) { if (*text++ != '.') return false; }
        else if (*text != '\0') return false;
    }
    *address = value;
    return true;
}

bool model_ipv4_subnets_overlap(uint32_t ip_a, uint32_t mask_a, uint32_t ip_b, uint32_t mask_b)
{
    /* Both masks are contiguous; the shorter prefix decides whether ranges intersect. */
    uint32_t common_mask = mask_a & mask_b;
    return (ip_a & common_mask) == (ip_b & common_mask);
}

static bool unicast(uint32_t ip)
{
    unsigned first = ip >> 24;
    return first > 0 && first != 127 && first < 224;
}

bool model_network_addresses_valid(uint32_t ip, uint32_t mask, uint32_t gateway, uint32_t dns)
{
    uint32_t hosts = ~mask;
    if (!mask || hosts < 3 || (hosts & (hosts + 1)) != 0) return false;
    if (!unicast(ip) || !unicast(gateway) || !unicast(dns) || ip == gateway) return false;
    if ((ip & mask) != (gateway & mask)) return false;
    uint32_t ip_host = ip & hosts, gateway_host = gateway & hosts;
    return ip_host && ip_host != hosts && gateway_host && gateway_host != hosts;
}
