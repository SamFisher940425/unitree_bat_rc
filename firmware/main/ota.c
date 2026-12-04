#include "ota.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include "board.h"
#include "controller.h"
#include "ota_policy.h"
#include "web_server.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_image_format.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

_Static_assert(sizeof(esp_image_header_t) == 24 && sizeof(esp_image_segment_header_t) == 8 &&
               sizeof(esp_app_desc_t) == 256, "Update prefix parser for SDK layout");
_Static_assert(offsetof(esp_image_header_t, chip_id) == 12 &&
               offsetof(esp_image_header_t, hash_appended) == 23 &&
               offsetof(esp_image_segment_header_t, data_len) == 4 &&
               offsetof(esp_app_desc_t, project_name) == 48, "Unexpected SDK prefix offsets");
_Static_assert(ESP_IMAGE_HEADER_MAGIC == OTA_IMAGE_MAGIC && ESP_CHIP_ID_ESP32C3 == OTA_C3_CHIP_ID &&
               ESP_APP_DESC_MAGIC_WORD == OTA_APP_DESC_MAGIC, "Unexpected SDK image constants");

#define OTA_BUFFER_BYTES 4096U
#define OTA_UPLOAD_TIMEOUT_US INT64_C(150000000)

typedef struct {
    httpd_req_t *request;
    const esp_partition_t *partition;
    size_t length;
    char request_id[APP_REQUEST_ID_MAX + 1];
} upload_t;

static control_result_t upload_health(void)
{
    board_snapshot_t board;
    controller_snapshot_t control;
    board_get_snapshot(&board); controller_get_snapshot(&control);
    int64_t now = esp_timer_get_time();
    if (!control.ready || !control.ota_active || now - control.worker_alive_us > 1000000)
        return CONTROL_NOT_READY;
    if (control.cutoff_tripped || board_coil_is_enabled()) return CONTROL_FAULT;
    if (!board.adc_calibrated || !board.battery_valid ||
        now - board.battery_sample_us > APP_SAMPLE_MAX_AGE_MS * 1000LL ||
        now - board.monitor_alive_us > 1000000) return CONTROL_ADC_UNAVAILABLE;
    return board.battery_mv < APP_OTA_MIN_BATTERY_MV ? CONTROL_LOW_BATTERY : CONTROL_OK;
}

static void finish_async(upload_t *upload)
{
    /* The SDK owns the async session until complete; never close it earlier. */
    httpd_handle_t server = upload->request->handle;
    int socket = httpd_req_to_sockfd(upload->request);
    /* Shutdown does not free the SDK session. Prevent leftover binary bytes being parsed as a new request. */
    shutdown(socket, SHUT_RDWR);
    httpd_req_async_handler_complete(upload->request);
    httpd_sess_trigger_close(server, socket);
    free(upload);
}

static void upload_worker(void *argument)
{
    upload_t *upload = argument;
    httpd_req_t *req = upload->request;
    uint8_t *buffer = malloc(OTA_BUFFER_BYTES);
    esp_ota_handle_t handle = 0;
    bool begun = false, selected = false;
    size_t received = 0;
    unsigned timeouts = 0;
    int status = 500;
    const char *code = "out_of_memory";
    const char *message = "Upload was not accepted";
    int64_t started = esp_timer_get_time();
    if (!buffer) goto failed;
    while (received < upload->length) {
        control_result_t health = upload_health();
        if (health != CONTROL_OK) {
            status = health == CONTROL_NOT_READY ? 503 : 422;
            code = controller_result_name(health); message = "Safety check interrupted the upload";
            goto failed;
        }
        if (esp_timer_get_time() - started > OTA_UPLOAD_TIMEOUT_US) {
            status = 408; code = "upload_timeout"; message = "Upload exceeded 150 seconds";
            goto failed;
        }
        /* Receive and validate the complete prefix before touching the inactive slot. */
        size_t wanted = begun ? upload->length - received : OTA_PREFIX_BYTES - received;
        if (wanted > OTA_BUFFER_BYTES) wanted = OTA_BUFFER_BYTES;
        uint8_t *destination = begun ? buffer : buffer + received;
        int count = httpd_req_recv(req, (char *)destination, wanted);
        if (count == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 3) continue;
        if (count <= 0) {
            status = count == HTTPD_SOCK_ERR_TIMEOUT ? 408 : 400;
            code = count == HTTPD_SOCK_ERR_TIMEOUT ? "upload_timeout" : "upload_interrupted";
            message = "Incomplete image; the previous boot selection is retained";
            goto failed;
        }
        timeouts = 0;
        received += (size_t)count;
        if (!begun) {
            if (received < OTA_PREFIX_BYTES) continue;
            ota_prefix_result_t prefix = ota_policy_check(buffer, received, upload->length, upload->partition->size);
            if (prefix != OTA_PREFIX_OK) {
                status = 422; code = ota_policy_error(prefix); message = "Use this project's ESP32-C3 application bin with SHA-256";
                goto failed;
            }
            if (esp_ota_begin(upload->partition, upload->length, &handle) != ESP_OK) {
                code = "ota_begin_failed"; message = "Could not prepare inactive application partition";
                goto failed;
            }
            begun = true;
            count = OTA_PREFIX_BYTES;
        }
        if (esp_ota_write(handle, buffer, (size_t)count) != ESP_OK) {
            code = "ota_write_failed"; message = "Inactive partition write failed";
            goto failed;
        }
    }
    control_result_t health = upload_health();
    if (health != CONTROL_OK) {
        status = 422; code = controller_result_name(health); message = "Final safety check failed";
        goto failed;
    }
    esp_err_t err = esp_ota_end(handle);
    begun = false; /* esp_ota_end frees its handle on both success and failure. */
    if (err != ESP_OK) {
        status = 422; code = "image_validation_failed"; message = "SDK image checksum, SHA-256 or chip validation failed";
        goto failed;
    }
    esp_partition_pos_t position = {.offset = upload->partition->address, .size = upload->partition->size};
    esp_image_metadata_t metadata = {0};
    if (esp_image_verify(ESP_IMAGE_VERIFY, &position, &metadata) != ESP_OK || metadata.image_len != upload->length) {
        status = 422; code = "image_length_mismatch"; message = "Image is invalid or includes trailing data";
        goto failed;
    }
    health = upload_health();
    if (health != CONTROL_OK) {
        status = 422; code = controller_result_name(health); message = "Safety check failed before boot selection";
        goto failed;
    }
    if (esp_ota_set_boot_partition(upload->partition) != ESP_OK) {
        code = "boot_selection_failed"; message = "Could not select validated image for next boot";
        goto failed;
    }
    selected = true;
    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "request_id", upload->request_id);
    cJSON_AddStringToObject(body, "state", "rebooting");
    cJSON_AddNumberToObject(body, "image_bytes", (double)received);
    httpd_resp_set_hdr(req, "Connection", "close");
    web_json(req, 202, body);
    goto done;
failed:
    board_shutdown();
    if (begun) esp_ota_abort(handle);
    /* No boot switch is attempted on any receive, write or validation failure. */
    web_error(req, status, code, message, upload->request_id);
done:
    free(buffer);
    finish_async(upload);
    if (selected) web_schedule_reboot(); /* Retain OTA exclusion until reset. */
    else controller_end_maintenance(MAINT_OTA);
    vTaskDelete(NULL);
}

static esp_err_t reject_upload(httpd_req_t *req, int status, const char *code, const char *message, const char *id)
{
    esp_err_t err = web_error(req, status, code, message, id);
    httpd_sess_trigger_close(req->handle, httpd_req_to_sockfd(req));
    return err;
}

esp_err_t ota_http_handler(httpd_req_t *req)
{
    if (!web_authorized(req)) return ESP_OK;
    char type[64], id[APP_REQUEST_ID_MAX + 1];
    const char mime[] = "application/octet-stream";
    if (httpd_req_get_hdr_value_str(req, "Content-Type", type, sizeof(type)) != ESP_OK ||
        strncasecmp(type, mime, sizeof(mime) - 1) != 0 ||
        (type[sizeof(mime) - 1] && type[sizeof(mime) - 1] != ';'))
        return reject_upload(req, 415, "unsupported_media_type", "Use application/octet-stream", NULL);
    if (httpd_req_get_hdr_value_str(req, "X-Request-ID", id, sizeof(id)) != ESP_OK || !model_request_id_valid(id))
        return reject_upload(req, 400, "invalid_request_id", "A valid X-Request-ID header is required", NULL);
    const esp_partition_t *partition = esp_ota_get_next_update_partition(NULL);
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!partition || !running || partition->address == running->address)
        return reject_upload(req, 503, "ota_partition_unavailable", "No inactive application partition", id);
    if (req->content_len < OTA_PREFIX_BYTES || req->content_len > partition->size)
        return reject_upload(req, req->content_len > partition->size ? 413 : 400, "invalid_image_size",
                             "Provide an application bin within the inactive partition size", id);
    control_result_t result = controller_begin_maintenance(MAINT_OTA);
    if (result != CONTROL_OK) {
        int status = result == CONTROL_BUSY ? 409 : result == CONTROL_NOT_READY ? 503 : 422;
        return reject_upload(req, status, controller_result_name(result), "OTA safety guard rejected the request", id);
    }
    upload_t *upload = calloc(1, sizeof(*upload));
    if (!upload) {
        controller_end_maintenance(MAINT_OTA);
        return reject_upload(req, 500, "out_of_memory", "Could not allocate upload worker", id);
    }
    upload->partition = partition; upload->length = req->content_len;
    memcpy(upload->request_id, id, strlen(id) + 1);
    if (httpd_req_async_handler_begin(req, &upload->request) != ESP_OK) {
        free(upload); controller_end_maintenance(MAINT_OTA);
        return reject_upload(req, 500, "out_of_memory", "Could not begin asynchronous upload", id);
    }
    if (xTaskCreate(upload_worker, "ota_upload", 8192, upload, 4, NULL) != pdPASS) {
        web_error(upload->request, 500, "out_of_memory", "Could not start upload worker", id);
        finish_async(upload); controller_end_maintenance(MAINT_OTA);
    }
    return ESP_OK;
}
