#include "control_model.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void)
{
    const action_times_t defaults = {500, 500, 2000};
    action_times_t invalid = defaults;
    assert(model_times_valid(&defaults));
    assert(model_pulse_budget_us(0) == 3000000);
    assert(model_pulse_budget_us(500000) == 3000000);
    assert(model_pulse_budget_us(1500000) == 2000000);
    assert(model_pulse_budget_us(3500000) == 0);
    assert(model_pulse_budget_us(UINT64_MAX) == 0);
    invalid.short_press_ms = UINT32_MAX; assert(!model_times_valid(&invalid));
    invalid = (action_times_t){1500, 500, 2800}; assert(!model_times_valid(&invalid));
    invalid = (action_times_t){50, 50, 100}; assert(model_times_valid(&invalid));
    assert(model_request_id_valid("a2ae4a6f-61f7-46f7-ae37-d99504dfec31"));
    assert(!model_request_id_valid(NULL) && !model_request_id_valid(""));
    assert(!model_request_id_valid("invalid/id") && !model_request_id_valid("a b"));
    char long_id[66]; memset(long_id, 'x', 65); long_id[65] = 0;
    assert(!model_request_id_valid(long_id)); long_id[64] = 0; assert(model_request_id_valid(long_id));

    action_sequence_t s = {0};
    assert(model_sequence_start(&s, &defaults, 100));
    assert(model_sequence_coil_on(&s));
    assert(!model_sequence_start(&s, &defaults, 101));
    model_sequence_step(&s, 599); assert(s.state == OP_SHORT_PRESS);
    model_sequence_step(&s, 600); assert(s.state == OP_RELEASE && !model_sequence_coil_on(&s));
    model_sequence_step(&s, 1100); assert(s.state == OP_LONG_PRESS && model_sequence_coil_on(&s));
    model_sequence_step(&s, 3100); assert(s.state == OP_COMPLETED && !model_sequence_coil_on(&s));
    model_sequence_step(&s, 9000); assert(s.state == OP_COMPLETED);
    assert(model_sequence_start(&s, &defaults, 10000));
    model_sequence_step(&s, 10701); assert(s.state == OP_FAILED && !model_sequence_coil_on(&s));
    s = (action_sequence_t){0}; assert(!model_sequence_start(&s, &defaults, UINT64_MAX - 100));
    assert(model_sequence_start(&s, &defaults, 10));
    model_sequence_step(&s, 9); assert(s.state == OP_FAILED);

    operation_history_t h;
    model_history_init(&h, 0x12345678);
    int index, duplicate;
    assert(model_reserve_operation(&h, "first", &defaults, 1, &index) == HISTORY_NEW);
    char original_id[18]; strcpy(original_id, h.records[index].operation_id);
    assert(model_reserve_operation(&h, "first", NULL, 2, &duplicate) == HISTORY_DUPLICATE);
    assert(duplicate == index && h.counter == 1);
    assert(model_reserve_operation(&h, "second", &defaults, 2, &duplicate) == HISTORY_BUSY);
    h.records[index].state = OP_COMPLETED;
    assert(model_reserve_operation(&h, "first", &defaults, 3, &duplicate) == HISTORY_DUPLICATE);
    for (unsigned i = 0; i < APP_OPERATION_CAPACITY; ++i) {
        char id[20]; snprintf(id, sizeof(id), "other-%u", i);
        assert(model_reserve_operation(&h, id, &defaults, 10 + i, &index) == HISTORY_NEW);
        h.records[index].state = OP_COMPLETED;
    }
    assert(model_find_request(&h, "first") == -1 && model_find_operation(&h, original_id) == -1);
    model_history_init(&h, 0x87654321);
    assert(model_reserve_operation(&h, "first", &defaults, 1, &index) == HISTORY_NEW);
    assert(strcmp(original_id, h.records[index].operation_id) != 0);

    uint32_t ip, mask, gateway, dns;
    assert(model_parse_ipv4("192.168.1.50", &ip));
    assert(model_parse_ipv4("255.255.255.0", &mask));
    assert(model_parse_ipv4("192.168.1.1", &gateway));
    assert(model_parse_ipv4("1.1.1.1", &dns));
    assert(model_network_addresses_valid(ip, mask, gateway, dns));
    assert(!model_network_addresses_valid(ip, 0xff00ff00, gateway, dns));
    assert(!model_network_addresses_valid(ip, mask, ip, dns));
    assert(!model_network_addresses_valid(0xc0a80100, mask, gateway, dns));
    assert(!model_network_addresses_valid(ip, mask, 0xc0a80201, dns));
    assert(!model_parse_ipv4("1.2.3", &ip) && !model_parse_ipv4("256.2.3.4", &ip));
    assert(!model_parse_ipv4("1.2.3.4x", &ip) && !model_parse_ipv4("1..3.4", &ip));
    assert(model_ipv4_subnets_overlap(0xc0a80401, 0xffffff00, 0xc0a804c8, 0xffffff80));
    assert(model_ipv4_subnets_overlap(0xc0a804c8, 0xffffff80, 0xc0a80401, 0xffffff00));
    assert(model_ipv4_subnets_overlap(0xc0a80401, 0xffffff00, 0xc0a80132, 0xffff0000));
    assert(!model_ipv4_subnets_overlap(0xc0a80501, 0xffffff00, 0xc0a804c8, 0xffffff80));
    assert(!model_ipv4_subnets_overlap(0x0afefe01, 0xffffff00, 0xc0a80132, 0x80000000));
    puts("PASS: timing bounds, single sequence, late failure, request validation, dedup/busy/eviction/reboot identity, IPv4 validation and AP subnet overlap");
    return 0;
}
