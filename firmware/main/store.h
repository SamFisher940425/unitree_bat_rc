#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "control_model.h"
#include "esp_err.h"

typedef struct {
    uint32_t configured;
    char ssid[33];
    char password[65];
    char device_name[33];
    uint32_t ip, netmask, gateway, dns;
} network_config_t;

esp_err_t store_init(void);
void store_get_times(action_times_t *times);
esp_err_t store_save_times(const action_times_t *times);
void store_get_network(network_config_t *config);
bool store_network_valid(const network_config_t *config);
esp_err_t store_save_network(const network_config_t *config);
/* Call after Wi-Fi has started, providing the hardware RNG's RF entropy source. */
esp_err_t store_ensure_token(void);
void store_get_token(char token[APP_TOKEN_HEX_LEN + 1]);
esp_err_t store_reset_token(char token[APP_TOKEN_HEX_LEN + 1]);
