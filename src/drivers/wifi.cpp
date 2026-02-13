#include "wifi.h"

#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "nvs_flash.h"

#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_ota_ops.h"

#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "esp_crt_bundle.h"
#include <string>

static const char *TAG = "WIFI";
static const char *NVS_NAMESPACE = "ota_store";
static const char *NVS_KEY_VERSION = "fw_version";
static const char *VERSION_URL = "https://anhndv96.github.io/bns/version.ini";
static const char *FIRMWARE_URL = "https://anhndv96.github.io/bns/firmware.bin";

static EventGroupHandle_t wifi_event_group;

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

static void wifi_event_handler(void* arg,
                                esp_event_base_t event_base,
                                int32_t event_id,
                                void* event_data)
{
    if (event_base == WIFI_EVENT &&
        event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    }
    else if (event_base == WIFI_EVENT &&
             event_id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupSetBits(wifi_event_group, WIFI_FAIL_BIT);
    }
    else if (event_base == IP_EVENT &&
             event_id == IP_EVENT_STA_GOT_IP) {
        xEventGroupSetBits(wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

bool wifi_init_sta(int timeout_ms)
{
    nvs_flash_init();
    esp_netif_init();
    esp_event_loop_create_default();
    esp_netif_create_default_wifi_sta();

    wifi_event_group = xEventGroupCreate();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_wifi_init(&cfg);

    esp_event_handler_instance_register(WIFI_EVENT,
                                         ESP_EVENT_ANY_ID,
                                         &wifi_event_handler,
                                         NULL,
                                         NULL);

    esp_event_handler_instance_register(IP_EVENT,
                                         IP_EVENT_STA_GOT_IP,
                                         &wifi_event_handler,
                                         NULL,
                                         NULL);

    wifi_config_t wifi_config = {};
    strcpy((char*)wifi_config.sta.ssid, "AX1000-WiFi6");
    strcpy((char*)wifi_config.sta.password, "password");

    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    esp_wifi_start();

    EventBits_t bits = xEventGroupWaitBits(
        wifi_event_group,
        WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
        pdFALSE,
        pdFALSE,
        pdMS_TO_TICKS(timeout_ms)
    );

    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "WiFi connected");
        return true;
    }

    ESP_LOGE(TAG, "WiFi connect timeout/fail");
    return false;
}



// std::string ota_get_server_version()
// {
//     esp_http_client_config_t config = {
//         .url = "https://anhndv96.github.io",
//         .crt_bundle_attach = esp_crt_bundle_attach, // Use this
//     };
//     config.url = VERSION_URL;
//     config.method = HTTP_METHOD_GET;

//     esp_http_client_handle_t client = esp_http_client_init(&config);
//     if (esp_http_client_perform(client) != ESP_OK) {
//         esp_http_client_cleanup(client);
//         return "";
//     }

//     char buffer[64] = {0};
//     int len = esp_http_client_read(client, buffer, sizeof(buffer)-1);

//     esp_http_client_cleanup(client);

//     if (len <= 0) return "";

//     return std::string(buffer);
// }

std::string ota_get_server_version()
{
    esp_http_client_config_t config = {};
    config.url = VERSION_URL;
    config.method = HTTP_METHOD_GET;
    config.crt_bundle_attach = esp_crt_bundle_attach;
    config.timeout_ms = 5000;

    esp_http_client_handle_t client = esp_http_client_init(&config);

    if (esp_http_client_open(client, 0) != ESP_OK) {
        ESP_LOGE("OTA", "HTTP open failed");
        esp_http_client_cleanup(client);
        return "";
    }

    int content_length = esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);

    ESP_LOGI("OTA", "HTTP Status = %d, content_length = %d",
             status, content_length);

    if (status != 200 || content_length <= 0) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return "";
    }

    std::string result;
    result.resize(content_length);

    int read_len = esp_http_client_read(
        client,
        result.data(),
        content_length
    );

    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    if (read_len <= 0) {
        ESP_LOGE("OTA", "Read body failed");
        return "";
    }

    ESP_LOGI("OTA", "Server raw response: %s",
             result.c_str());

    return result;
}


std::string ota_get_current_version()
{
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK)
        return "1.0.0";

    size_t required_size = 0;
    if (nvs_get_str(handle, NVS_KEY_VERSION, NULL, &required_size) != ESP_OK) {
        nvs_close(handle);
        return "1.0.0";
    }

    std::string version(required_size, '\0');
    nvs_get_str(handle, NVS_KEY_VERSION, version.data(), &required_size);

    nvs_close(handle);
    return version;
}
esp_err_t ota_set_current_version(const std::string& version)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;

    err = nvs_set_str(handle, NVS_KEY_VERSION, version.c_str());
    if (err == ESP_OK)
        nvs_commit(handle);

    nvs_close(handle);
    return err;
}
static void trim(std::string& s)
{
    s.erase(0, s.find_first_not_of(" \n\r\t"));
    s.erase(s.find_last_not_of(" \n\r\t") + 1);
}
bool ota_is_new_version(std::string server_version)
{
    std::string current = ota_get_current_version();

    trim(server_version);
    trim(current);
    if (server_version.length() > 5)
        server_version = server_version.substr(0, 5);

    if (current.length() > 5)
        current = current.substr(0, 5);

    ESP_LOGI("OTA", "Compare [%s] vs [%s]",
             server_version.c_str(),
             current.c_str());

    return server_version != current;
}

bool wifi_do_ota(const char *url)
{
    esp_http_client_config_t http_config = {
        .url = "https://anhndv96.github.io",
        .crt_bundle_attach = esp_crt_bundle_attach, // Use this
    };
    http_config.url = url;
    http_config.timeout_ms = 10000;

    // Cho phép HTTP hoặc HTTPS không verify cert
    http_config.skip_cert_common_name_check = true;\
    http_config.transport_type = HTTP_TRANSPORT_OVER_TCP;

    esp_https_ota_config_t ota_config = {};
    ota_config.http_config = &http_config;

    if (esp_https_ota(&ota_config) == ESP_OK) {
        return true;
    }
    else
    {
        return false;
    }
}

void check_and_update_ota()
{
    ESP_LOGI("OTA", "===== OTA CHECK START =====");

    if (!wifi_init_sta(10000)) {
        ESP_LOGE("OTA", "WiFi connection failed. Cancel OTA.");
        return;
    }

    ESP_LOGI("OTA", "WiFi connected");

    std::string current_version = ota_get_current_version();
    ESP_LOGI("OTA", "Current version (NVS): %s",
             current_version.c_str());

    std::string server_version = ota_get_server_version();

    if (server_version.empty()) {
        ESP_LOGE("OTA", "Failed to get server version");
        return;
    }

    ESP_LOGI("OTA", "Server version: %s",
             server_version.c_str());

    if (!ota_is_new_version(server_version)) {
        ESP_LOGI("OTA", "No new version. OTA skipped.");
        return;
    }

    ESP_LOGI("OTA", "New version detected. Starting OTA...");

    if (wifi_do_ota(FIRMWARE_URL)) {
        ESP_LOGI("OTA", "OTA SUCCESS");

        if (ota_set_current_version(server_version) == ESP_OK) {
            ESP_LOGI("OTA", "Saved new version to NVS");
        } else {
            ESP_LOGE("OTA", "Failed to save version to NVS");
        }

        ESP_LOGI("OTA", "Restarting device...");
        vTaskDelay(pdMS_TO_TICKS(1000));
        esp_restart();
    } else {
        ESP_LOGE("OTA", "OTA FAILED");
    }

    ESP_LOGI("OTA", "===== OTA CHECK END =====");
}
