#include "esp_err.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "board.h"
#include "controller.h"
#include "store.h"
#include "network.h"
#include "web_server.h"
#include "ota.h"

static const char *TAG = "unitree_bat_rc";

static void boot_failure(const char *stage, esp_err_t error, bool pending_verify)
{
    board_shutdown();
    ESP_LOGE(TAG, "Startup failed at %s: %s; actions remain disabled", stage, esp_err_to_name(error));
    if (pending_verify) {
        esp_err_t rollback = esp_ota_mark_app_invalid_rollback_and_reboot();
        ESP_LOGE(TAG, "Rollback unavailable: %s; output remains off", esp_err_to_name(rollback));
    }
    /* Do not mark an unhealthy image valid or enter an uncontrolled reset loop. */
    for (;;) { board_shutdown(); vTaskDelay(pdMS_TO_TICKS(1000)); }
}

static bool self_test_healthy(void)
{
    board_snapshot_t board;
    controller_snapshot_t control;
    network_snapshot_t network;
    board_get_snapshot(&board); controller_get_snapshot(&control); network_get_snapshot(&network);
    int64_t now = esp_timer_get_time();
    return board.adc_calibrated && board.battery_valid && board.battery_sample_us > 0 &&
        now - board.battery_sample_us <= APP_SAMPLE_MAX_AGE_MS * 1000LL &&
        board.monitor_alive_us > 0 && now - board.monitor_alive_us <= 1000000 &&
        control.worker_alive_us > 0 && now - control.worker_alive_us <= 1000000 &&
        !control.cutoff_tripped && !board_coil_is_enabled() && network.initialized;
    /* STA connectivity and battery charge level are not firmware health tests. */
}

void app_main(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    esp_err_t state_error = running ? esp_ota_get_state_partition(running, &state) : ESP_ERR_NOT_FOUND;
    bool pending_verify = state_error == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY;
    esp_err_t error = board_init();
    if (error != ESP_OK) boot_failure("board", error, pending_verify);
    if (!running || (state_error != ESP_OK && state_error != ESP_ERR_NOT_FOUND))
        boot_failure("running_partition", state_error, pending_verify);
#define START(stage, call) do { error = (call); if (error != ESP_OK) boot_failure(stage, error, pending_verify); } while (0)
    START("storage", store_init());
    START("controller", controller_init());
    START("network", network_init());
    START("token", store_ensure_token());
    START("http", web_start(ota_http_handler));
#undef START
    ESP_LOGI(TAG, "Startup self-test; coil off, pending_verify=%d", pending_verify);
    int64_t started = esp_timer_get_time(), healthy_since = 0;
    bool reported = false;
    for (;;) {
        int64_t now = esp_timer_get_time();
        bool healthy = self_test_healthy();
        if (!healthy) healthy_since = 0;
        else if (!healthy_since) healthy_since = now;
        if (healthy_since && now - started >= 10000000 && now - healthy_since >= 3000000) {
            if (pending_verify) {
                error = esp_ota_mark_app_valid_cancel_rollback();
                if (error != ESP_OK) boot_failure("confirm_image", error, true);
            }
            controller_set_ready(true);
            ESP_LOGI(TAG, "Self-test passed; action requires an explicit authenticated trigger");
            return;
        }
        if (now - started >= 15000000) {
            if (pending_verify) boot_failure("self_test", ESP_ERR_INVALID_STATE, true);
            if (!reported) {
                ESP_LOGW(TAG, "Self-test not healthy; AP/status remain available, actions and OTA disabled");
                reported = true;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
