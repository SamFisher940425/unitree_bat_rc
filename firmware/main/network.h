#pragma once
#include "controller.h"
#include "store.h"
#include "esp_wifi.h"

typedef struct {
    bool initialized, wifi_connected, ap_active, token_access_allowed;
    int wifi_rssi;
    char ip_address[16], ap_ip_address[16], ap_ssid[33], device_id[24];
    char config_state[16], config_error[40];
} network_snapshot_t;

esp_err_t network_init(void);
void network_get_snapshot(network_snapshot_t *snapshot);
void network_enter_provisioning(void);
control_result_t network_submit_config(const network_config_t *config);
esp_err_t network_scan(wifi_ap_record_t *records, uint16_t *count);
void network_format_ipv4(uint32_t address, char text[16]);
uint32_t network_setup_address_for(const network_config_t *config);
