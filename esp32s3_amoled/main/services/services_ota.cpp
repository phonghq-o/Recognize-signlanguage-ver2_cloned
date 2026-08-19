#include "services_ota.h"

#include <cstring>

#include "esp_crt_bundle.h"
#include "esp_https_ota.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"

namespace {
static const char *TAG = "AURA_OTA";
}

bool ota_service_install(const char *https_url)
{
    if (https_url == nullptr || strncmp(https_url, "https://", 8) != 0) {
        ESP_LOGE(TAG, "OTA requires an HTTPS URL");
        return false;
    }

    esp_http_client_config_t http_config = {};
    http_config.url = https_url;
    http_config.crt_bundle_attach = esp_crt_bundle_attach;
    http_config.timeout_ms = 30000;
    http_config.keep_alive_enable = true;

    esp_https_ota_config_t ota_config = {};
    ota_config.http_config = &http_config;
    ota_config.partial_http_download = true;
    ota_config.max_http_request_size = 64 * 1024;

    ESP_LOGI(TAG, "Starting signed OTA update");
    const esp_err_t result = esp_https_ota(&ota_config);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "OTA failed: %s", esp_err_to_name(result));
        return false;
    }

    ESP_LOGI(TAG, "OTA complete; restarting into the pending image");
    esp_restart();
    return true;
}

bool ota_service_confirm_running_image(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
    if (running == nullptr || esp_ota_get_state_partition(running, &state) != ESP_OK) {
        return false;
    }
    if (state != ESP_OTA_IMG_PENDING_VERIFY) {
        return true;
    }
    const esp_err_t result = esp_ota_mark_app_valid_cancel_rollback();
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "Could not confirm running OTA image: %s", esp_err_to_name(result));
        return false;
    }
    ESP_LOGI(TAG, "Running OTA image marked valid");
    return true;
}
