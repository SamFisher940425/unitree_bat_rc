#include "network.h"
#include <stdio.h>
#include <string.h>
#include "board.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/inet.h"

#define NET_IP BIT0
#define NET_DISCONNECTED BIT1
#define NET_AP_REQUEST BIT2
#define NET_CANDIDATE BIT3
#define AP_TIMEOUT_US (600LL * 1000000)
static SemaphoreHandle_t s_lock, s_scan_lock;
static EventGroupHandle_t s_events;
static esp_netif_t *s_sta, *s_ap;
static network_snapshot_t s_status;
static network_config_t s_candidate;
static bool s_candidate_pending;
static int64_t s_ap_deadline;
static esp_event_handler_instance_t s_wifi_handler, s_ip_handler;

void network_format_ipv4(uint32_t ip, char text[16])
{
    snprintf(text, 16, "%u.%u.%u.%u", (unsigned)(ip >> 24), (unsigned)((ip >> 16) & 255),
             (unsigned)((ip >> 8) & 255), (unsigned)(ip & 255));
}

uint32_t network_setup_address_for(const network_config_t *c)
{
    const uint32_t addresses[] = {0xc0a80401, 0xc0a80501, 0xac1ffe01, 0x0afefe01};
    for (unsigned i = 0; i < sizeof(addresses) / sizeof(addresses[0]); ++i)
        if (!c->configured || !model_ipv4_subnets_overlap(addresses[i], 0xffffff00, c->ip, c->netmask))
            return addresses[i];
    return addresses[0];
}

void network_get_snapshot(network_snapshot_t *snapshot)
{
    xSemaphoreTake(s_lock, portMAX_DELAY); *snapshot = s_status; xSemaphoreGive(s_lock);
}

static void config_result(const char *state, const char *error)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(s_status.config_state, sizeof(s_status.config_state), "%s", state);
    snprintf(s_status.config_error, sizeof(s_status.config_error), "%s", error ? error : "");
    xSemaphoreGive(s_lock);
}

static void event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)data;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_status.wifi_connected = false; s_status.ip_address[0] = 0;
        xSemaphoreGive(s_lock);
        xEventGroupSetBits(s_events, NET_DISCONNECTED);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) xEventGroupSetBits(s_events, NET_IP);
}

static void refresh_link(void)
{
    wifi_ap_record_t access_point;
    esp_netif_ip_info_t ip;
    bool connected = esp_wifi_sta_get_ap_info(&access_point) == ESP_OK &&
        esp_netif_get_ip_info(s_sta, &ip) == ESP_OK && ip.ip.addr;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.wifi_connected = connected;
    if (connected) {
        s_status.wifi_rssi = access_point.rssi;
        network_format_ipv4(ntohl(ip.ip.addr), s_status.ip_address);
    } else s_status.ip_address[0] = 0;
    xSemaphoreGive(s_lock);
}

static esp_err_t set_ap_address(uint32_t address)
{
    esp_netif_ip_info_t old;
    if (esp_netif_get_ip_info(s_ap, &old) == ESP_OK && ntohl(old.ip.addr) == address) return ESP_OK;
    esp_netif_dhcps_stop(s_ap);
    const esp_netif_ip_info_t ip = {
        .ip.addr = htonl(address), .gw.addr = htonl(address), .netmask.addr = htonl(0xffffff00),
    };
    esp_err_t err = esp_netif_set_ip_info(s_ap, &ip);
    if (err != ESP_OK) return err;
    err = esp_netif_dhcps_start(s_ap);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED) return err;
    /* Existing AP leases must renew after a subnet change. */
    esp_wifi_deauth_sta(0);
    return ESP_OK;
}

static esp_err_t open_ap(bool physical, const network_config_t *network)
{
    uint32_t address = network_setup_address_for(network);
    esp_err_t err = set_ap_address(address);
    if (err != ESP_OK) return err;
    err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (err != ESP_OK) return err;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.ap_active = true;
    s_status.token_access_allowed = physical || s_status.token_access_allowed;
    network_format_ipv4(address, s_status.ap_ip_address);
    s_ap_deadline = esp_timer_get_time() + AP_TIMEOUT_US;
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

static void close_ap(void)
{
    if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_status.ap_active = false; s_status.token_access_allowed = false;
    xSemaphoreGive(s_lock);
}

static esp_err_t apply_station(const network_config_t *network, bool connect)
{
    esp_wifi_scan_stop();
    wifi_ap_record_t previous_ap;
    bool was_connected = esp_wifi_sta_get_ap_info(&previous_ap) == ESP_OK;
    xEventGroupClearBits(s_events, NET_DISCONNECTED);
    esp_wifi_disconnect();
    if (was_connected)
        xEventGroupWaitBits(s_events, NET_DISCONNECTED, pdTRUE, pdFALSE, pdMS_TO_TICKS(2000));
    xEventGroupClearBits(s_events, NET_IP | NET_DISCONNECTED);
    wifi_config_t wifi = {0};
    memcpy(wifi.sta.ssid, network->ssid, strlen(network->ssid));
    memcpy(wifi.sta.password, network->password, strlen(network->password));
    wifi.sta.threshold.authmode = WIFI_AUTH_OPEN;
    wifi.sta.threshold.rssi = -127;
    wifi.sta.pmf_cfg.capable = true;
    wifi.sta.pmf_cfg.required = false;
    wifi.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wifi);
    if (err != ESP_OK) return err;
    err = esp_netif_dhcpc_stop(s_sta);
    if (err != ESP_OK && err != ESP_ERR_ESP_NETIF_DHCP_ALREADY_STOPPED) return err;
    const esp_netif_ip_info_t ip = {
        .ip.addr = htonl(network->ip), .gw.addr = htonl(network->gateway),
        .netmask.addr = htonl(network->netmask),
    };
    if ((err = esp_netif_set_ip_info(s_sta, &ip)) != ESP_OK) return err;
    esp_netif_dns_info_t dns = {0};
    dns.ip.type = ESP_IPADDR_TYPE_V4;
    dns.ip.u_addr.ip4.addr = htonl(network->dns);
    if ((err = esp_netif_set_dns_info(s_sta, ESP_NETIF_DNS_MAIN, &dns)) != ESP_OK) return err;
    return connect ? esp_wifi_connect() : ESP_OK;
}

static bool candidate_connected(const network_config_t *candidate)
{
    wifi_ap_record_t ap;
    esp_netif_ip_info_t ip;
    return esp_wifi_sta_get_ap_info(&ap) == ESP_OK &&
        strncmp((const char *)ap.ssid, candidate->ssid, sizeof(ap.ssid)) == 0 &&
        esp_netif_get_ip_info(s_sta, &ip) == ESP_OK && ntohl(ip.ip.addr) == candidate->ip;
}

static void validate_candidate(void)
{
    network_config_t candidate, previous;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    candidate = s_candidate;
    s_candidate_pending = false;
    xSemaphoreGive(s_lock);
    store_get_network(&previous);
    vTaskDelay(pdMS_TO_TICKS(200)); /* Let the HTTP 202 response leave before changing addresses. */
    network_snapshot_t status;
    network_get_snapshot(&status);
    esp_err_t err = open_ap(status.token_access_allowed, &candidate);
    if (err == ESP_OK) err = apply_station(&candidate, true);
    bool connected = false;
    int64_t until = esp_timer_get_time() + 30000000;
    while (err == ESP_OK && esp_timer_get_time() < until) {
        EventBits_t bits = xEventGroupWaitBits(s_events, NET_IP | NET_DISCONNECTED,
                                              pdTRUE, pdFALSE, pdMS_TO_TICKS(500));
        if ((bits & NET_IP) && candidate_connected(&candidate)) { connected = true; break; }
        if (bits & NET_DISCONNECTED) {
            vTaskDelay(pdMS_TO_TICKS(250));
            esp_wifi_connect(); /* Bounded Wi-Fi verification, never an actuator retry. */
        }
    }
    if (connected) err = store_save_network(&candidate);
    if (connected && err == ESP_OK) {
        config_result("saved", NULL);
        close_ap();
    } else {
        config_result("failed", connected ? "storage_error" : "connection_failed");
        esp_wifi_disconnect();
        open_ap(status.token_access_allowed, &previous);
        if (previous.configured) apply_station(&previous, true);
    }
    refresh_link();
    controller_end_maintenance(MAINT_NETWORK);
}

static void network_task(void *unused)
{
    (void)unused;
    int64_t reconnect_at = esp_timer_get_time() + 5000000;
    unsigned backoff_s = 1;
    for (;;) {
        EventBits_t bits = xEventGroupWaitBits(s_events,
            NET_AP_REQUEST | NET_CANDIDATE | NET_DISCONNECTED | NET_IP, pdTRUE, pdFALSE, pdMS_TO_TICKS(500));
        network_config_t saved;
        store_get_network(&saved);
        if (bits & NET_AP_REQUEST) {
            if (controller_begin_maintenance(MAINT_NETWORK) == CONTROL_OK) {
                if (open_ap(true, &saved) != ESP_OK) config_result("failed", "ap_start_failed");
                controller_end_maintenance(MAINT_NETWORK);
            } else ESP_LOGW("network", "Setup key ignored while controller is busy");
        }
        if (bits & NET_CANDIDATE) { validate_candidate(); continue; }
        refresh_link();
        network_snapshot_t status;
        network_get_snapshot(&status);
        int64_t now = esp_timer_get_time();
        if (status.ap_active && now >= s_ap_deadline) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
            s_status.token_access_allowed = false;
            xSemaphoreGive(s_lock);
            if (saved.configured) close_ap();
            else s_ap_deadline = now + AP_TIMEOUT_US; /* Keep an unconfigured device recoverable. */
        }
        if (status.wifi_connected) backoff_s = 1;
        else if (saved.configured && now >= reconnect_at) {
            esp_wifi_connect();
            reconnect_at = now + backoff_s * 1000000LL;
            if (backoff_s < 30) backoff_s = backoff_s * 2 > 30 ? 30 : backoff_s * 2;
        }
    }
}

void network_enter_provisioning(void)
{
    if (s_events) xEventGroupSetBits(s_events, NET_AP_REQUEST);
}

control_result_t network_submit_config(const network_config_t *config)
{
    if (!store_network_valid(config)) return CONTROL_INVALID;
    control_result_t result = controller_begin_maintenance(MAINT_NETWORK);
    if (result != CONTROL_OK) return result;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_candidate_pending) {
        xSemaphoreGive(s_lock);
        controller_end_maintenance(MAINT_NETWORK);
        return CONTROL_BUSY;
    }
    s_candidate = *config;
    s_candidate_pending = true;
    snprintf(s_status.config_state, sizeof(s_status.config_state), "validating");
    s_status.config_error[0] = 0;
    xSemaphoreGive(s_lock);
    xEventGroupSetBits(s_events, NET_CANDIDATE);
    return CONTROL_OK;
}

esp_err_t network_scan(wifi_ap_record_t *records, uint16_t *count)
{
    if (xSemaphoreTake(s_scan_lock, 0) != pdTRUE) return ESP_ERR_INVALID_STATE;
    if (controller_begin_maintenance(MAINT_NETWORK) != CONTROL_OK) {
        xSemaphoreGive(s_scan_lock); return ESP_ERR_INVALID_STATE;
    }
    const wifi_scan_config_t scan = {.show_hidden = true};
    esp_err_t err = esp_wifi_scan_start(&scan, true);
    if (err == ESP_OK) err = esp_wifi_scan_get_ap_records(count, records);
    if (err != ESP_OK) esp_wifi_clear_ap_list();
    controller_end_maintenance(MAINT_NETWORK);
    xSemaphoreGive(s_scan_lock);
    return err;
}

esp_err_t network_init(void)
{
    s_lock = xSemaphoreCreateMutex(); s_scan_lock = xSemaphoreCreateMutex();
    s_events = xEventGroupCreate();
    if (!s_lock || !s_scan_lock || !s_events) return ESP_ERR_NO_MEM;
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK) return err;
    if ((err = esp_event_loop_create_default()) != ESP_OK) return err;
    s_sta = esp_netif_create_default_wifi_sta(); s_ap = esp_netif_create_default_wifi_ap();
    if (!s_sta || !s_ap) return ESP_ERR_NO_MEM;
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    if ((err = esp_wifi_init(&init)) != ESP_OK) return err;
    if ((err = esp_wifi_set_storage(WIFI_STORAGE_RAM)) != ESP_OK) return err;
    if ((err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
            event_handler, NULL, &s_wifi_handler)) != ESP_OK) return err;
    if ((err = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
            event_handler, NULL, &s_ip_handler)) != ESP_OK) return err;
    uint8_t mac[6];
    if ((err = esp_read_mac(mac, ESP_MAC_WIFI_STA)) != ESP_OK) return err;
    snprintf(s_status.device_id, sizeof(s_status.device_id), "ubrc-%02x%02x%02x%02x%02x%02x",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    uint8_t ap_mac[6];
    if ((err = esp_wifi_get_mac(WIFI_IF_AP, ap_mac)) != ESP_OK) return err;
    snprintf(s_status.ap_ssid, sizeof(s_status.ap_ssid), "Unitree-Bat-RC-%02X%02X", ap_mac[4], ap_mac[5]);
    wifi_config_t ap = {0};
    memcpy(ap.ap.ssid, s_status.ap_ssid, strlen(s_status.ap_ssid));
    ap.ap.ssid_len = strlen(s_status.ap_ssid);
    /* Public setup-password formula; no actual device credential is logged or checked in. */
    snprintf((char *)ap.ap.password, sizeof(ap.ap.password), "UBRC-%02X%02X%02X", ap_mac[3], ap_mac[4], ap_mac[5]);
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK; ap.ap.max_connection = 4; ap.ap.channel = 1;
    ap.ap.pmf_cfg.capable = true;
    /* Prime the protected AP config before the radio starts; avoid a transient open AP. */
    if ((err = esp_wifi_set_mode(WIFI_MODE_APSTA)) != ESP_OK) return err;
    if ((err = esp_wifi_set_config(WIFI_IF_AP, &ap)) != ESP_OK) return err;
    network_config_t saved;
    store_get_network(&saved);
    /* The station interface must exist for scans even before the first credentials are saved. */
    if ((err = esp_wifi_set_mode(saved.configured ? WIFI_MODE_STA : WIFI_MODE_APSTA)) != ESP_OK) return err;
    uint32_t setup_ip = network_setup_address_for(&saved);
    if ((err = set_ap_address(setup_ip)) != ESP_OK) return err;
    network_format_ipv4(setup_ip, s_status.ap_ip_address);
    if (saved.configured && (err = apply_station(&saved, false)) != ESP_OK) return err;
    if ((err = esp_wifi_start()) != ESP_OK) return err;
    if ((err = esp_wifi_set_ps(WIFI_PS_NONE)) != ESP_OK) return err;
    if (saved.configured) esp_wifi_connect();
    s_status.ap_active = !saved.configured;
    s_ap_deadline = esp_timer_get_time() + AP_TIMEOUT_US;
    snprintf(s_status.config_state, sizeof(s_status.config_state), "idle");
    s_status.initialized = true;
    if (xTaskCreate(network_task, "network", 6144, NULL, 4, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    board_set_key_handler(network_enter_provisioning);
    ESP_LOGI("network", "Wi-Fi initialized for %s", s_status.device_id);
    return ESP_OK;
}
