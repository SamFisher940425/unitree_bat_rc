#include "web_server.h"
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include "esp_app_desc.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_ota_ops.h"
#include "lwip/inet.h"
#include "board.h"
#include "board_config.h"
#include "controller.h"
#include "network.h"
#include "store.h"
#include "socket_address.h"

static httpd_handle_t s_server;
static esp_timer_handle_t s_reboot_timer;
static char s_last_token_request[APP_REQUEST_ID_MAX + 1];
static char s_reboot_request[APP_REQUEST_ID_MAX + 1];
static bool s_ota_available;

typedef struct { const uint8_t *start, *end; const char *type; } asset_t;
#define EMBED(name) extern const uint8_t name##_start[] asm("_binary_" #name "_start"); \
                   extern const uint8_t name##_end[] asm("_binary_" #name "_end")
EMBED(web_index); EMBED(web_provision); EMBED(web_update);
EMBED(web_style); EMBED(web_common); EMBED(web_app); EMBED(web_setup); EMBED(web_ota);

static const char *status_text(int status)
{
    switch (status) {
    case 200: return "200 OK"; case 202: return "202 Accepted";
    case 400: return "400 Bad Request"; case 401: return "401 Unauthorized";
    case 403: return "403 Forbidden"; case 404: return "404 Not Found";
    case 408: return "408 Request Timeout"; case 409: return "409 Conflict";
    case 413: return "413 Content Too Large"; case 415: return "415 Unsupported Media Type";
    case 422: return "422 Unprocessable Content"; case 503: return "503 Service Unavailable";
    default: return "500 Internal Server Error";
    }
}

esp_err_t web_json(httpd_req_t *req, int status, cJSON *body)
{
    char *text = body ? cJSON_PrintUnformatted(body) : NULL;
    httpd_resp_set_status(req, status_text(text ? status : 500));
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    if (status >= 400) httpd_resp_set_hdr(req, "Connection", "close");
    esp_err_t err = httpd_resp_send(req, text ? text : "{\"error\":{\"code\":\"out_of_memory\"}}", HTTPD_RESP_USE_STRLEN);
    free(text); cJSON_Delete(body);
    return err;
}

esp_err_t web_error(httpd_req_t *req, int status, const char *code, const char *message, const char *id)
{
    cJSON *body = cJSON_CreateObject();
    cJSON *error = cJSON_AddObjectToObject(body, "error");
    cJSON_AddStringToObject(error, "code", code);
    cJSON_AddStringToObject(error, "message", message);
    if (id) cJSON_AddStringToObject(body, "request_id", id);
    return web_json(req, status, body);
}

bool web_authorized(httpd_req_t *req)
{
    char header[80], token[APP_TOKEN_HEX_LEN + 1];
    size_t length = httpd_req_get_hdr_value_len(req, "Authorization");
    bool valid = length == 7 + APP_TOKEN_HEX_LEN &&
        httpd_req_get_hdr_value_str(req, "Authorization", header, sizeof(header)) == ESP_OK &&
        strncasecmp(header, "Bearer ", 7) == 0;
    store_get_token(token);
    if (valid) {
        volatile unsigned difference = 0;
        for (size_t i = 0; i < APP_TOKEN_HEX_LEN; ++i) difference |= (unsigned char)header[7 + i] ^ (unsigned char)token[i];
        valid = token[0] && difference == 0;
    }
    if (!valid) {
        web_error(req, 401, "unauthorized", "A valid Bearer token is required", NULL);
        if (req->content_len) httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));
    }
    return valid;
}

static bool ap_request(httpd_req_t *req, bool sensitive)
{
    network_snapshot_t network;
    network_get_snapshot(&network);
    struct sockaddr_storage local = {0};
    socklen_t size = sizeof(local);
    uint32_t address;
    bool valid = network.ap_active && model_parse_ipv4(network.ap_ip_address, &address) &&
        getsockname(httpd_req_to_sockfd(req), (struct sockaddr *)&local, &size) == 0 &&
        socket_address_matches_ipv4((const struct sockaddr *)&local, size, address);
    if (sensitive) valid = valid && network.token_access_allowed;
    return valid;
}

static bool require_ap(httpd_req_t *req, bool sensitive)
{
    if (ap_request(req, sensitive)) return true;
    web_error(req, 403, sensitive ? "physical_presence_required" : "ap_interface_required",
              sensitive ? "Hold the physical setup key for 3 seconds and use the AP interface" :
                          "Use the active provisioning AP interface", NULL);
    if (req->content_len) httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));
    return false;
}

static cJSON *read_json(httpd_req_t *req)
{
    char type[64];
    if (httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK ||
        strncasecmp(type, "application/json", 16) != 0 || (type[16] && type[16] != ';')) {
        web_error(req, 415, "unsupported_media_type", "Use application/json", NULL);
        httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req)); return NULL;
    }
    if (!req->content_len || req->content_len > 2048) {
        web_error(req, req->content_len > 2048 ? 413 : 400, "invalid_body", "JSON body must be 1-2048 bytes", NULL);
        httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req)); return NULL;
    }
    char *buffer = malloc(req->content_len + 1);
    if (!buffer) {
        web_error(req, 500, "out_of_memory", "Request allocation failed", NULL);
        httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req)); return NULL;
    }
    size_t offset = 0;
    unsigned timeouts = 0;
    while (offset < req->content_len) {
        int received = httpd_req_recv(req, buffer + offset, req->content_len - offset);
        if (received == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts <= 3) continue;
        if (received <= 0) {
            free(buffer); web_error(req, 408, "request_timeout", "Incomplete request body", NULL);
            httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req)); return NULL;
        }
        offset += received;
    }
    buffer[offset] = 0;
    const char *end = NULL;
    cJSON *body = cJSON_ParseWithLengthOpts(buffer, offset + 1, &end, true);
    bool valid = body && cJSON_IsObject(body) && end == buffer + offset;
    if (valid) {
        for (const cJSON *a = body->child; a && valid; a = a->next)
            for (const cJSON *b = a->next; b; b = b->next)
                if (strcmp(a->string, b->string) == 0) { valid = false; break; }
    }
    free(buffer);
    if (!valid) { cJSON_Delete(body); web_error(req, 400, "invalid_json", "Use one JSON object with unique keys", NULL); return NULL; }
    return body;
}

static bool allowed_keys(const cJSON *body, const char *const *allowed, size_t count)
{
    for (const cJSON *key = body->child; key; key = key->next) {
        bool found = false;
        for (size_t i = 0; i < count; ++i) if (strcmp(key->string, allowed[i]) == 0) found = true;
        if (!found) return false;
    }
    return true;
}

static bool copy_string(const cJSON *body, const char *key, char *out, size_t capacity)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(body, key);
    if (!cJSON_IsString(item) || !item->valuestring || strlen(item->valuestring) >= capacity) return false;
    memcpy(out, item->valuestring, strlen(item->valuestring) + 1);
    return true;
}

static bool request_id(const cJSON *body, char id[APP_REQUEST_ID_MAX + 1])
{
    return copy_string(body, "request_id", id, APP_REQUEST_ID_MAX + 1) && model_request_id_valid(id);
}

static bool unsigned_field(const cJSON *body, const char *key, uint32_t *out)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(body, key);
    if (!cJSON_IsNumber(item) || !(item->valuedouble >= 0 && item->valuedouble <= UINT32_MAX)) return false;
    *out = (uint32_t)item->valuedouble;
    return item->valuedouble == (double)*out;
}

static cJSON *times_json(const action_times_t *times)
{
    cJSON *body = cJSON_CreateObject();
    cJSON_AddNumberToObject(body, "short_press_ms", times->short_press_ms);
    cJSON_AddNumberToObject(body, "release_ms", times->release_ms);
    cJSON_AddNumberToObject(body, "long_press_ms", times->long_press_ms);
    return body;
}

static cJSON *operation_json(const operation_record_t *record)
{
    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "operation_id", record->operation_id);
    cJSON_AddStringToObject(body, "request_id", record->request_id);
    cJSON_AddStringToObject(body, "state", model_state_name(record->state));
    cJSON_AddNumberToObject(body, "accepted_ms", (double)record->accepted_ms);
    cJSON_AddNumberToObject(body, "started_ms", (double)record->started_ms);
    cJSON_AddNumberToObject(body, "ended_ms", (double)record->ended_ms);
    cJSON_AddItemToObject(body, "timing", times_json(&record->times));
    if (record->error) {
        cJSON *error = cJSON_AddObjectToObject(body, "error");
        cJSON_AddStringToObject(error, "code", model_error_name(record->error));
    } else cJSON_AddNullToObject(body, "error");
    return body;
}

static esp_err_t control_error(httpd_req_t *req, control_result_t result, const char *id)
{
    int status = 409;
    if (result == CONTROL_INVALID) status = 400;
    else if (result == CONTROL_NOT_FOUND) status = 404;
    else if (result == CONTROL_NOT_READY) status = 503;
    else if (result == CONTROL_LOW_BATTERY || result == CONTROL_ADC_UNAVAILABLE || result == CONTROL_FAULT) status = 422;
    return web_error(req, status, controller_result_name(result), "Request was not accepted; inspect device status", id);
}

static esp_err_t info_handler(httpd_req_t *req)
{
    if (!web_authorized(req)) return ESP_OK;
    network_snapshot_t network;
    network_config_t saved;
    network_get_snapshot(&network); store_get_network(&saved);
    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "device_id", network.device_id);
    cJSON_AddStringToObject(body, "device_name", saved.device_name);
    cJSON_AddStringToObject(body, "firmware_version", esp_app_get_description()->version);
    cJSON_AddStringToObject(body, "idf_version", esp_get_idf_version());
    cJSON_AddStringToObject(body, "chip_model", "esp32c3");
    cJSON_AddNumberToObject(body, "flash_size_configured_bytes", 4 * 1024 * 1024);
    cJSON_AddNumberToObject(body, "operation_record_capacity", APP_OPERATION_CAPACITY);
    cJSON_AddBoolToObject(body, "history_persistent", false);
    cJSON_AddBoolToObject(body, "hardware_validation_pending", true);
    cJSON_AddBoolToObject(body, "ota_available", s_ota_available);
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    cJSON_AddNumberToObject(body, "ota_slot_bytes", next ? next->size : 0);
    return web_json(req, 200, body);
}

static esp_err_t status_handler(httpd_req_t *req)
{
    if (!web_authorized(req)) return ESP_OK;
    board_snapshot_t board;
    controller_snapshot_t control;
    network_snapshot_t network;
    board_get_snapshot(&board); controller_get_snapshot(&control); network_get_snapshot(&network);
    int64_t now = esp_timer_get_time();
    bool monitor_fresh = board.monitor_alive_us > 0 && now - board.monitor_alive_us <= 1000000;
    bool vbus_valid = board.vbus_valid && monitor_fresh;
    bool battery_valid = board.adc_calibrated && board.battery_valid && monitor_fresh &&
        now - board.battery_sample_us <= APP_SAMPLE_MAX_AGE_MS * 1000LL;
    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "device_id", network.device_id);
    cJSON_AddStringToObject(body, "firmware_version", esp_app_get_description()->version);
    if (network.wifi_connected) {
        cJSON_AddStringToObject(body, "ip_address", network.ip_address);
        cJSON_AddNumberToObject(body, "wifi_rssi", network.wifi_rssi);
    } else { cJSON_AddNullToObject(body, "ip_address"); cJSON_AddNullToObject(body, "wifi_rssi"); }
    cJSON_AddBoolToObject(body, "wifi_connected", network.wifi_connected);
    if (battery_valid) cJSON_AddNumberToObject(body, "battery_mv", board.battery_mv);
    else cJSON_AddNullToObject(body, "battery_mv");
    if (vbus_valid) cJSON_AddBoolToObject(body, "usb_vbus_present", board.vbus_present);
    else cJSON_AddNullToObject(body, "usb_vbus_present");
    cJSON_AddStringToObject(body, "target_power_estimate", !vbus_valid ? "unknown" : board.vbus_present ? "likely_on" : "likely_off");
    cJSON_AddBoolToObject(body, "coil_active", board_coil_is_enabled());
    cJSON *io = cJSON_AddObjectToObject(body, "io");
    if (monitor_fresh) {
        cJSON_AddNumberToObject(io, "coil_en_level", board.coil_output_level);
        cJSON_AddNumberToObject(io, "vbus_input_level", board.vbus_input_level);
        cJSON_AddNumberToObject(io, "config_key_input_level", board.config_key_input_level);
        cJSON_AddBoolToObject(io, "config_key_pressed", board.config_key_pressed);
    } else {
        cJSON_AddNullToObject(io, "coil_en_level"); cJSON_AddNullToObject(io, "vbus_input_level");
        cJSON_AddNullToObject(io, "config_key_input_level"); cJSON_AddNullToObject(io, "config_key_pressed");
    }
    cJSON_AddBoolToObject(io, "adc_calibrated", board.adc_calibrated);
    bool adc_fresh = monitor_fresh && board.battery_sample_us > 0 &&
        now - board.battery_sample_us <= APP_SAMPLE_MAX_AGE_MS * 1000LL;
    cJSON_AddNumberToObject(io, "adc_good_samples", adc_fresh ? board.adc_good_samples : 0);
    cJSON_AddNumberToObject(io, "adc_raw_max", BOARD_BATTERY_ADC_MAX_RAW);
    if (adc_fresh && board.adc_calibrated && board.adc_good_samples >= 8) {
        cJSON_AddNumberToObject(io, "adc_raw", board.adc_raw);
        cJSON_AddNumberToObject(io, "adc_pin_mv", board.adc_pin_mv);
        cJSON_AddNumberToObject(io, "adc_full_scale_samples", board.adc_full_scale_samples);
        cJSON_AddBoolToObject(io, "adc_full_scale", board.adc_full_scale_samples > 0);
    } else {
        cJSON_AddNullToObject(io, "adc_raw"); cJSON_AddNullToObject(io, "adc_pin_mv");
        cJSON_AddNullToObject(io, "adc_full_scale_samples"); cJSON_AddNullToObject(io, "adc_full_scale");
    }
    cJSON_AddBoolToObject(body, "ready", control.ready);
    cJSON_AddBoolToObject(body, "busy", control.operation_active || control.maintenance != MAINT_NONE);
    cJSON_AddStringToObject(body, "operation_state", control.operation_active ? model_state_name(control.last_operation.state) : "idle");
    cJSON_AddItemToObject(body, "last_operation", control.has_last_operation ? operation_json(&control.last_operation) : cJSON_CreateNull());
    cJSON_AddBoolToObject(body, "ota_active", control.ota_active);
    cJSON_AddNumberToObject(body, "uptime_s", (double)(now / 1000000));
    const char *fault = control.cutoff_tripped ? "safety_timeout" : !board.adc_calibrated || !battery_valid ? "adc_unavailable" :
        board.battery_mv < APP_ACTION_MIN_BATTERY_MV ? "low_battery" : !control.ready ? "starting" : NULL;
    if (fault) {
        cJSON *error = cJSON_AddObjectToObject(body, "fault");
        cJSON_AddStringToObject(error, "code", fault);
    } else cJSON_AddNullToObject(body, "fault");
    return web_json(req, 200, body);
}

static esp_err_t trigger_handler(httpd_req_t *req)
{
    if (!web_authorized(req)) return ESP_OK;
    cJSON *body = read_json(req);
    if (!body) return ESP_OK;
    const char *const keys[] = {"request_id"};
    char id[APP_REQUEST_ID_MAX + 1];
    if (!allowed_keys(body, keys, 1) || !request_id(body, id)) {
        cJSON_Delete(body); return control_error(req, CONTROL_INVALID, NULL);
    }
    cJSON_Delete(body);
    operation_record_t record;
    control_result_t result = controller_trigger(id, &record);
    if (result != CONTROL_OK && result != CONTROL_DUPLICATE) return control_error(req, result, id);
    body = operation_json(&record);
    cJSON_AddBoolToObject(body, "deduplicated", result == CONTROL_DUPLICATE);
    return web_json(req, result == CONTROL_OK || model_state_active(record.state) ? 202 : 200, body);
}

static esp_err_t operation_handler(httpd_req_t *req)
{
    if (!web_authorized(req)) return ESP_OK;
    operation_record_t record;
    control_result_t result;
    const char *prefix = "/api/v1/operations/";
    if (strncmp(req->uri, prefix, strlen(prefix)) == 0) {
        const char *id = req->uri + strlen(prefix);
        if (strlen(id) != 17) return control_error(req, CONTROL_NOT_FOUND, NULL);
        result = controller_get_operation(id, &record);
    } else {
        char query[128], id[APP_REQUEST_ID_MAX + 1];
        if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
            httpd_query_key_value(query, "request_id", id, sizeof(id)) != ESP_OK || !model_request_id_valid(id))
            return control_error(req, CONTROL_INVALID, NULL);
        result = controller_get_request(id, &record);
    }
    return result == CONTROL_OK ? web_json(req, 200, operation_json(&record)) : control_error(req, result, NULL);
}

static esp_err_t config_get_handler(httpd_req_t *req)
{
    if (!web_authorized(req)) return ESP_OK;
    action_times_t times; store_get_times(&times);
    cJSON *body = times_json(&times), *limits = cJSON_AddObjectToObject(body, "limits");
#define LIMIT(name, value) cJSON_AddNumberToObject(limits, name, value)
    LIMIT("short_min_ms", APP_SHORT_MIN_MS); LIMIT("short_max_ms", APP_SHORT_MAX_MS);
    LIMIT("release_min_ms", APP_RELEASE_MIN_MS); LIMIT("release_max_ms", APP_RELEASE_MAX_MS);
    LIMIT("long_min_ms", APP_LONG_MIN_MS); LIMIT("long_max_ms", APP_LONG_MAX_MS);
    LIMIT("max_continuous_on_ms", APP_MAX_CONTINUOUS_ON_MS); LIMIT("max_total_on_ms", APP_MAX_TOTAL_ON_MS);
    LIMIT("max_sequence_ms", APP_MAX_SEQUENCE_MS); LIMIT("action_min_battery_mv", APP_ACTION_MIN_BATTERY_MV);
    LIMIT("ota_min_battery_mv", APP_OTA_MIN_BATTERY_MV); LIMIT("sample_max_age_ms", APP_SAMPLE_MAX_AGE_MS);
#undef LIMIT
    cJSON_AddBoolToObject(limits, "experimental", true);
    return web_json(req, 200, body);
}

static esp_err_t config_put_handler(httpd_req_t *req)
{
    if (!web_authorized(req)) return ESP_OK;
    cJSON *body = read_json(req);
    if (!body) return ESP_OK;
    const char *const keys[] = {"request_id", "short_press_ms", "release_ms", "long_press_ms"};
    action_times_t times;
    char id[APP_REQUEST_ID_MAX + 1];
    bool valid = allowed_keys(body, keys, 4) && request_id(body, id) &&
        unsigned_field(body, "short_press_ms", &times.short_press_ms) &&
        unsigned_field(body, "release_ms", &times.release_ms) &&
        unsigned_field(body, "long_press_ms", &times.long_press_ms) && model_times_valid(&times);
    cJSON_Delete(body);
    if (!valid) return control_error(req, CONTROL_INVALID, NULL);
    control_result_t result = controller_begin_maintenance(MAINT_CONFIG);
    if (result != CONTROL_OK) return control_error(req, result, id);
    esp_err_t err = store_save_times(&times);
    controller_end_maintenance(MAINT_CONFIG);
    if (err != ESP_OK) return web_error(req, 500, "storage_error", "Settings were not confirmed saved", id);
    body = times_json(&times); cJSON_AddStringToObject(body, "request_id", id);
    return web_json(req, 200, body);
}

static void reboot_callback(void *unused) { (void)unused; board_shutdown(); esp_restart(); }

void web_schedule_reboot(void)
{
    board_shutdown();
    if (esp_timer_start_once(s_reboot_timer, 500000) != ESP_OK) esp_restart();
}

static esp_err_t reboot_handler(httpd_req_t *req)
{
    if (!web_authorized(req)) return ESP_OK;
    cJSON *body = read_json(req);
    if (!body) return ESP_OK;
    const char *const keys[] = {"request_id"};
    char id[APP_REQUEST_ID_MAX + 1];
    bool valid = allowed_keys(body, keys, 1) && request_id(body, id);
    cJSON_Delete(body);
    if (!valid) return control_error(req, CONTROL_INVALID, NULL);
    controller_snapshot_t snapshot; controller_get_snapshot(&snapshot);
    bool duplicate = snapshot.maintenance == MAINT_REBOOT && strcmp(id, s_reboot_request) == 0;
    control_result_t result = duplicate ? CONTROL_OK : controller_begin_maintenance(MAINT_REBOOT);
    if (result != CONTROL_OK) return control_error(req, result, id);
    memcpy(s_reboot_request, id, strlen(id) + 1);
    body = cJSON_CreateObject(); cJSON_AddStringToObject(body, "request_id", id);
    cJSON_AddStringToObject(body, "state", "rebooting");
    esp_err_t err = web_json(req, 202, body);
    if (!duplicate) web_schedule_reboot();
    return err;
}

static cJSON *network_config_json(const network_config_t *config)
{
    cJSON *body = cJSON_CreateObject();
    cJSON_AddBoolToObject(body, "configured", config->configured != 0);
    cJSON_AddStringToObject(body, "ssid", config->ssid);
    cJSON_AddStringToObject(body, "device_name", config->device_name);
    char ip[16];
    network_format_ipv4(config->ip, ip); cJSON_AddStringToObject(body, "ip_address", ip);
    network_format_ipv4(config->netmask, ip); cJSON_AddStringToObject(body, "netmask", ip);
    network_format_ipv4(config->gateway, ip); cJSON_AddStringToObject(body, "gateway", ip);
    network_format_ipv4(config->dns, ip); cJSON_AddStringToObject(body, "dns", ip);
    return body;
}

static esp_err_t setup_status_handler(httpd_req_t *req)
{
    if (!require_ap(req, false)) return ESP_OK;
    network_snapshot_t network; network_get_snapshot(&network);
    network_config_t saved; store_get_network(&saved);
    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "device_id", network.device_id);
    cJSON_AddStringToObject(body, "ap_ssid", network.ap_ssid);
    cJSON_AddStringToObject(body, "ap_ip_address", network.ap_ip_address);
    cJSON_AddStringToObject(body, "config_state", network.config_state);
    cJSON_AddStringToObject(body, "config_error", network.config_error);
    cJSON_AddBoolToObject(body, "wifi_connected", network.wifi_connected);
    cJSON_AddBoolToObject(body, "token_access_allowed", network.token_access_allowed);
    cJSON_AddItemToObject(body, "saved_network", network_config_json(&saved));
    return web_json(req, 200, body);
}

static esp_err_t scan_handler(httpd_req_t *req)
{
    if (!require_ap(req, false)) return ESP_OK;
    uint16_t count = 20;
    wifi_ap_record_t *records = calloc(count, sizeof(*records));
    if (!records) return web_error(req, 500, "out_of_memory", "Scan allocation failed", NULL);
    esp_err_t err = network_scan(records, &count);
    if (err != ESP_OK) { free(records); return web_error(req, 409, "scan_busy", "Scan is unavailable while busy", NULL); }
    cJSON *body = cJSON_CreateObject(), *list = cJSON_AddArrayToObject(body, "networks");
    for (unsigned i = 0; i < count; ++i) {
        char ssid[33] = {0}; memcpy(ssid, records[i].ssid, 32);
        cJSON *entry = cJSON_CreateObject();
        cJSON_AddStringToObject(entry, "ssid", ssid);
        cJSON_AddNumberToObject(entry, "rssi", records[i].rssi);
        cJSON_AddBoolToObject(entry, "secure", records[i].authmode != WIFI_AUTH_OPEN);
        cJSON_AddItemToArray(list, entry);
    }
    free(records);
    return web_json(req, 200, body);
}

static esp_err_t setup_config_handler(httpd_req_t *req)
{
    if (!require_ap(req, false)) return ESP_OK;
    cJSON *body = read_json(req);
    if (!body) return ESP_OK;
    const char *const keys[] = {"request_id", "ssid", "password", "device_name", "ip_address", "netmask", "gateway", "dns"};
    network_config_t config = {.configured = 1};
    char id[APP_REQUEST_ID_MAX + 1], ip[16], mask[16], gateway[16], dns[16];
    bool valid = allowed_keys(body, keys, 8) && request_id(body, id) &&
        copy_string(body, "ssid", config.ssid, sizeof(config.ssid)) &&
        copy_string(body, "password", config.password, sizeof(config.password)) &&
        copy_string(body, "device_name", config.device_name, sizeof(config.device_name)) &&
        copy_string(body, "ip_address", ip, sizeof(ip)) && copy_string(body, "netmask", mask, sizeof(mask)) &&
        copy_string(body, "gateway", gateway, sizeof(gateway)) && copy_string(body, "dns", dns, sizeof(dns)) &&
        model_parse_ipv4(ip, &config.ip) && model_parse_ipv4(mask, &config.netmask) &&
        model_parse_ipv4(gateway, &config.gateway) && model_parse_ipv4(dns, &config.dns) && store_network_valid(&config);
    cJSON_Delete(body);
    if (!valid) return control_error(req, CONTROL_INVALID, NULL);
    control_result_t result = network_submit_config(&config);
    if (result != CONTROL_OK) return control_error(req, result, id);
    char setup_ip[16]; network_format_ipv4(network_setup_address_for(&config), setup_ip);
    body = cJSON_CreateObject(); cJSON_AddStringToObject(body, "request_id", id);
    cJSON_AddStringToObject(body, "state", "validating");
    cJSON_AddStringToObject(body, "candidate_ip", ip);
    cJSON_AddStringToObject(body, "setup_ip_address", setup_ip);
    return web_json(req, 202, body);
}

static esp_err_t token_handler(httpd_req_t *req)
{
    if (!require_ap(req, true)) return ESP_OK;
    char token[APP_TOKEN_HEX_LEN + 1];
    if (req->method == HTTP_POST) {
        cJSON *body = read_json(req);
        if (!body) return ESP_OK;
        const char *const keys[] = {"request_id"};
        char id[APP_REQUEST_ID_MAX + 1];
        bool valid = allowed_keys(body, keys, 1) && request_id(body, id);
        cJSON_Delete(body);
        if (!valid) return control_error(req, CONTROL_INVALID, NULL);
        if (strcmp(id, s_last_token_request) != 0) {
            control_result_t result = controller_begin_maintenance(MAINT_TOKEN);
            if (result != CONTROL_OK) return control_error(req, result, id);
            esp_err_t err = store_reset_token(token);
            controller_end_maintenance(MAINT_TOKEN);
            if (err != ESP_OK) return web_error(req, 500, "storage_error", "Token change was not confirmed saved", id);
            memcpy(s_last_token_request, id, strlen(id) + 1);
        }
    }
    store_get_token(token);
    cJSON *body = cJSON_CreateObject(); cJSON_AddStringToObject(body, "token", token);
    return web_json(req, 200, body);
}

static esp_err_t send_asset(httpd_req_t *req, const asset_t *asset)
{
    httpd_resp_set_type(req, asset->type);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    return httpd_resp_send(req, (const char *)asset->start, asset->end - asset->start);
}

static esp_err_t asset_handler(httpd_req_t *req) { return send_asset(req, req->user_ctx); }

static esp_err_t root_handler(httpd_req_t *req)
{
    asset_t asset = ap_request(req, false) ?
        (asset_t){web_provision_start, web_provision_end, "text/html; charset=utf-8"} :
        (asset_t){web_index_start, web_index_end, "text/html; charset=utf-8"};
    return send_asset(req, &asset);
}

static esp_err_t provision_handler(httpd_req_t *req)
{
    if (!require_ap(req, false)) return ESP_OK;
    return asset_handler(req);
}

static esp_err_t register_handler(const char *uri, httpd_method_t method, esp_err_t (*handler)(httpd_req_t *), void *context)
{
    const httpd_uri_t route = {.uri = uri, .method = method, .handler = handler, .user_ctx = context};
    return httpd_register_uri_handler(s_server, &route);
}

esp_err_t web_start(esp_err_t (*ota_handler)(httpd_req_t *))
{
    s_ota_available = ota_handler != NULL;
    const esp_timer_create_args_t timer = {.callback = reboot_callback, .name = "safe_reboot"};
    esp_err_t err = esp_timer_create(&timer, &s_reboot_timer);
    if (err != ESP_OK) return err;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 8192; config.max_uri_handlers = 26; config.max_open_sockets = 5;
    config.lru_purge_enable = true; config.recv_wait_timeout = 5; config.send_wait_timeout = 5;
    config.uri_match_fn = httpd_uri_match_wildcard;
    if ((err = httpd_start(&s_server, &config)) != ESP_OK) return err;
#define ROUTE(uri, method, handler) do { err = register_handler(uri, method, handler, NULL); if (err != ESP_OK) return err; } while (0)
    ROUTE("/api/v1/info", HTTP_GET, info_handler);
    ROUTE("/api/v1/status", HTTP_GET, status_handler);
    ROUTE("/api/v1/trigger", HTTP_POST, trigger_handler);
    ROUTE("/api/v1/operations", HTTP_GET, operation_handler);
    ROUTE("/api/v1/operations/*", HTTP_GET, operation_handler);
    ROUTE("/api/v1/config", HTTP_GET, config_get_handler);
    ROUTE("/api/v1/config", HTTP_PUT, config_put_handler);
    ROUTE("/api/v1/reboot", HTTP_POST, reboot_handler);
    if (ota_handler) ROUTE("/api/v1/ota", HTTP_POST, ota_handler);
    ROUTE("/provision/status", HTTP_GET, setup_status_handler);
    ROUTE("/provision/scan", HTTP_GET, scan_handler);
    ROUTE("/provision/config", HTTP_POST, setup_config_handler);
    ROUTE("/provision/token", HTTP_GET, token_handler);
    ROUTE("/provision/token", HTTP_POST, token_handler);
    ROUTE("/", HTTP_GET, root_handler);
#undef ROUTE
    static const struct { const char *uri; asset_t asset; bool setup_only; } assets[] = {
        {"/control", {web_index_start, web_index_end, "text/html; charset=utf-8"}, false},
        {"/provision", {web_provision_start, web_provision_end, "text/html; charset=utf-8"}, true},
        {"/update", {web_update_start, web_update_end, "text/html; charset=utf-8"}, false},
        {"/style.css", {web_style_start, web_style_end, "text/css; charset=utf-8"}, false},
        {"/common.js", {web_common_start, web_common_end, "text/javascript; charset=utf-8"}, false},
        {"/app.js", {web_app_start, web_app_end, "text/javascript; charset=utf-8"}, false},
        {"/setup.js", {web_setup_start, web_setup_end, "text/javascript; charset=utf-8"}, false},
        {"/update.js", {web_ota_start, web_ota_end, "text/javascript; charset=utf-8"}, false},
    };
    for (size_t i = 0; i < sizeof(assets) / sizeof(assets[0]); ++i) {
        err = register_handler(assets[i].uri, HTTP_GET,
            assets[i].setup_only ? provision_handler : asset_handler, (void *)&assets[i].asset);
        if (err != ESP_OK) return err;
    }
    return ESP_OK;
}
