#include "store.h"
#include <string.h>
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"

#define STORAGE_VERSION 1U
typedef struct { uint32_t version; action_times_t times; } timing_blob_t;
typedef struct { uint32_t version; network_config_t network; } network_blob_t;
static SemaphoreHandle_t s_lock;
static nvs_handle_t s_nvs;
static action_times_t s_times = {APP_DEFAULT_SHORT_MS, APP_DEFAULT_RELEASE_MS, APP_DEFAULT_LONG_MS};
static network_config_t s_network = {.device_name = "Unitree Bat RC"};
static char s_token[APP_TOKEN_HEX_LEN + 1];

static bool terminated(const char *text, size_t size)
{
    return memchr(text, 0, size) != NULL;
}

bool store_network_valid(const network_config_t *c)
{
    if (!c || c->configured != 1 || !terminated(c->ssid, sizeof(c->ssid)) ||
        !terminated(c->password, sizeof(c->password)) ||
        !terminated(c->device_name, sizeof(c->device_name))) return false;
    size_t ssid = strlen(c->ssid), password = strlen(c->password), name = strlen(c->device_name);
    if (!ssid || ssid > 32 || !name || name > 32 || (password && password < 8) || password > 64) return false;
    if (password == 64) {
        for (size_t i = 0; i < password; ++i) {
            char ch = c->password[i];
            if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))) return false;
        }
    }
    for (size_t i = 0; i < name; ++i) if ((unsigned char)c->device_name[i] < 32) return false;
    return model_network_addresses_valid(c->ip, c->netmask, c->gateway, c->dns);
}

esp_err_t store_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) return ESP_ERR_NO_MEM;
    esp_err_t err = nvs_flash_init();
    /* Never erase user credentials automatically on NVS errors. */
    if (err != ESP_OK) return err;
    err = nvs_open("ubrc", NVS_READWRITE, &s_nvs);
    if (err != ESP_OK) return err;
    timing_blob_t timing = {0};
    size_t size = sizeof(timing);
    err = nvs_get_blob(s_nvs, "times", &timing, &size);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        timing = (timing_blob_t){.version = STORAGE_VERSION, .times = s_times};
        err = nvs_set_blob(s_nvs, "times", &timing, sizeof(timing));
        if (err == ESP_OK) err = nvs_commit(s_nvs);
    } else if (err == ESP_OK) {
        if (size != sizeof(timing) || timing.version != STORAGE_VERSION || !model_times_valid(&timing.times))
            return ESP_ERR_INVALID_STATE;
        s_times = timing.times;
    }
    if (err != ESP_OK) return err;
    network_blob_t network = {0};
    size = sizeof(network);
    err = nvs_get_blob(s_nvs, "network", &network, &size);
    if (err == ESP_OK) {
        if (size != sizeof(network) || network.version != STORAGE_VERSION || !store_network_valid(&network.network))
            return ESP_ERR_INVALID_STATE;
        s_network = network.network;
    } else if (err != ESP_ERR_NVS_NOT_FOUND) return err;
    size = sizeof(s_token);
    err = nvs_get_str(s_nvs, "token", s_token, &size);
    if (err == ESP_ERR_NVS_NOT_FOUND) { s_token[0] = 0; return ESP_OK; }
    if (err != ESP_OK) return err;
    if (size != sizeof(s_token)) return ESP_ERR_INVALID_STATE;
    for (size_t i = 0; i < APP_TOKEN_HEX_LEN; ++i)
        if (!((s_token[i] >= '0' && s_token[i] <= '9') || (s_token[i] >= 'a' && s_token[i] <= 'f')))
            return ESP_ERR_INVALID_STATE;
    return ESP_OK;
}

void store_get_times(action_times_t *times)
{
    xSemaphoreTake(s_lock, portMAX_DELAY); *times = s_times; xSemaphoreGive(s_lock);
}

esp_err_t store_save_times(const action_times_t *times)
{
    if (!model_times_valid(times)) return ESP_ERR_INVALID_ARG;
    timing_blob_t blob = {.version = STORAGE_VERSION, .times = *times};
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = nvs_set_blob(s_nvs, "times", &blob, sizeof(blob));
    if (err == ESP_OK) err = nvs_commit(s_nvs);
    if (err == ESP_OK) s_times = *times;
    xSemaphoreGive(s_lock);
    return err;
}

void store_get_network(network_config_t *config)
{
    xSemaphoreTake(s_lock, portMAX_DELAY); *config = s_network; xSemaphoreGive(s_lock);
}

esp_err_t store_save_network(const network_config_t *config)
{
    if (!store_network_valid(config)) return ESP_ERR_INVALID_ARG;
    network_blob_t blob = {.version = STORAGE_VERSION, .network = *config};
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = nvs_set_blob(s_nvs, "network", &blob, sizeof(blob));
    if (err == ESP_OK) err = nvs_commit(s_nvs);
    if (err == ESP_OK) s_network = *config;
    xSemaphoreGive(s_lock);
    return err;
}

void store_get_token(char token[APP_TOKEN_HEX_LEN + 1])
{
    xSemaphoreTake(s_lock, portMAX_DELAY); memcpy(token, s_token, sizeof(s_token)); xSemaphoreGive(s_lock);
}

esp_err_t store_reset_token(char token[APP_TOKEN_HEX_LEN + 1])
{
    uint8_t bytes[APP_TOKEN_BYTES];
    char next[APP_TOKEN_HEX_LEN + 1];
    static const char hex[] = "0123456789abcdef";
    esp_fill_random(bytes, sizeof(bytes));
    for (size_t i = 0; i < sizeof(bytes); ++i) {
        next[i * 2] = hex[bytes[i] >> 4]; next[i * 2 + 1] = hex[bytes[i] & 15];
    }
    next[APP_TOKEN_HEX_LEN] = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = nvs_set_str(s_nvs, "token", next);
    if (err == ESP_OK) err = nvs_commit(s_nvs);
    if (err == ESP_OK) {
        memcpy(s_token, next, sizeof(s_token));
        if (token) memcpy(token, next, sizeof(s_token));
    }
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t store_ensure_token(void)
{
    char token[APP_TOKEN_HEX_LEN + 1];
    store_get_token(token);
    return token[0] ? ESP_OK : store_reset_token(NULL);
}
