#pragma once
#include "esp_http_server.h"
#include "cJSON.h"

esp_err_t web_start(esp_err_t (*ota_handler)(httpd_req_t *));
bool web_authorized(httpd_req_t *request);
esp_err_t web_json(httpd_req_t *request, int status, cJSON *owned_body);
esp_err_t web_error(httpd_req_t *request, int status, const char *code,
                    const char *message, const char *request_id);
void web_schedule_reboot(void);
