#include "services_wifi.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_sntp.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "nvs.h"
#include "services_lcd.h"

namespace {

static const char *TAG = "AURA_WIFI";
static constexpr EventBits_t CONNECTED_BIT = BIT0;
static constexpr EventBits_t CONFIGURED_BIT = BIT1;
static constexpr EventBits_t PORTAL_ACTIVE_BIT = BIT2;
static constexpr EventBits_t TIME_SYNCED_BIT = BIT3;
static constexpr uint32_t DEFAULT_CONNECT_TIMEOUT_MS = 15000;
static constexpr const char *DEFAULT_PORTAL_PASSWORD = "AURA-2026";
static constexpr size_t DNS_PACKET_MAX = 512;

static WifiServiceConfig s_cfg = {};
static WifiServiceStatus s_status = {};
static EventGroupHandle_t s_events = nullptr;
static SemaphoreHandle_t s_mutex = nullptr;
static TaskHandle_t s_dns_task = nullptr;
static httpd_handle_t s_httpd = nullptr;
static esp_netif_t *s_sta_netif = nullptr;
static esp_netif_t *s_ap_netif = nullptr;
static bool s_started = false;
static bool s_enabled = false;
static bool s_have_credentials = false;
static bool s_portal_is_open = false;
// Set before taking the station offline for setup.  The disconnect event is
// asynchronous, so without this guard its handler would immediately try to
// reconnect to the old network and destabilize the setup AP.
static bool s_provisioning_requested = false;
static uint8_t s_retry_count = 0;
static char s_saved_ssid[33] = {};
static char s_saved_password[65] = {};
static char s_portal_password[65] = {};
static char s_device_id[24] = {};
static char s_device_secret[65] = {};

// Read by the console without touching a possibly stopping HTTP server handle.
static std::atomic<unsigned> s_http_opened{0}, s_http_closed{0}, s_http_requests{0};
static std::atomic<unsigned> s_http_send_errors{0}, s_http_recv_errors{0}, s_http_close_errors{0};
static std::atomic<int> s_http_last_error{0};
static std::atomic<unsigned> s_dns_polls{0}, s_dns_packets{0}, s_dns_errors{0};
static std::atomic<int> s_dns_last_errno{0};

static esp_err_t portal_socket_open(httpd_handle_t, int)
{
    ++s_http_opened;
    return ESP_OK;
}

static void portal_socket_close(httpd_handle_t, int socket_fd)
{
    ++s_http_closed;
    // A custom close callback replaces httpd's default socket close.
    if (close(socket_fd) < 0) {
        const int error = errno;
        ESP_LOGW(TAG, "Portal socket close failed: fd=%d errno=%d", socket_fd, error);
    }
}

static void post_wifi_event(WifiServiceState state, const char *text)
{
    ChatUiEvent event = {};
    event.type = CHAT_UI_EVENT_WIFI;
    event.state = state == WIFI_SERVICE_CONNECTED ? CHAT_UI_READY : CHAT_UI_OFFLINE;
    strlcpy(event.text, text != nullptr ? text : "Wi-Fi --", sizeof(event.text));
    lcd_service_post_chat_event(&event);
}

static void set_state(WifiServiceState state)
{
    if (s_mutex != nullptr) {
        xSemaphoreTake(s_mutex, portMAX_DELAY);
    }
    s_status.state = state;
    if (s_mutex != nullptr) {
        xSemaphoreGive(s_mutex);
    }
}

static bool nvs_load_string(const char *name_space, const char *key, char *out, size_t out_len)
{
    nvs_handle_t handle = 0;
    if (nvs_open(name_space, NVS_READONLY, &handle) != ESP_OK) {
        return false;
    }
    size_t required = out_len;
    const esp_err_t err = nvs_get_str(handle, key, out, &required);
    nvs_close(handle);
    return err == ESP_OK && out[0] != '\0';
}

static bool nvs_save_credentials(const char *ssid, const char *password)
{
    nvs_handle_t handle = 0;
    if (nvs_open("aura_wifi", NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }
    esp_err_t err = nvs_set_str(handle, "ssid", ssid);
    if (err == ESP_OK) {
        err = nvs_set_str(handle, "password", password);
    }
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return err == ESP_OK;
}

static void ensure_device_identity(const char *configured_secret)
{
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_device_id,
             sizeof(s_device_id),
             "AURA-%02X%02X%02X%02X%02X%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    snprintf(s_status.setup_ssid,
             sizeof(s_status.setup_ssid),
             "AURA-SETUP-%02X%02X",
             mac[4], mac[5]);

    if (configured_secret != nullptr && configured_secret[0] != '\0') {
        strlcpy(s_device_secret, configured_secret, sizeof(s_device_secret));
        return;
    }
    if (nvs_load_string("aura_auth", "secret", s_device_secret, sizeof(s_device_secret))) {
        return;
    }

    static const char hex[] = "0123456789abcdef";
    uint8_t random_bytes[32] = {};
    esp_fill_random(random_bytes, sizeof(random_bytes));
    for (size_t i = 0; i < sizeof(random_bytes); ++i) {
        s_device_secret[i * 2] = hex[random_bytes[i] >> 4];
        s_device_secret[i * 2 + 1] = hex[random_bytes[i] & 0x0f];
    }
    s_device_secret[64] = '\0';

    nvs_handle_t handle = 0;
    if (nvs_open("aura_auth", NVS_READWRITE, &handle) == ESP_OK) {
        nvs_set_str(handle, "secret", s_device_secret);
        nvs_commit(handle);
        nvs_close(handle);
    }
    ESP_LOGW(TAG, "Generated new device signing secret; register device id %s with the backend", s_device_id);
}

static void time_sync_notification(struct timeval *value)
{
    if (value == nullptr || s_events == nullptr) {
        return;
    }
    xEventGroupSetBits(s_events, TIME_SYNCED_BIT);
    ESP_LOGI(TAG, "System clock synchronized: unix=%lld",
             static_cast<long long>(value->tv_sec));
}

static void start_time_sync()
{
    if (esp_sntp_enabled()) {
        esp_sntp_restart();
        ESP_LOGI(TAG, "SNTP restarted after station connection");
        return;
    }
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_set_time_sync_notification_cb(time_sync_notification);
    esp_sntp_setservername(0, const_cast<char *>("time.google.com"));
#if CONFIG_LWIP_SNTP_MAX_SERVERS > 1
    esp_sntp_setservername(1, const_cast<char *>("pool.ntp.org"));
#endif
#if CONFIG_LWIP_SNTP_MAX_SERVERS > 2
    esp_sntp_setservername(2, const_cast<char *>("time.cloudflare.com"));
#endif
    esp_sntp_init();
    ESP_LOGI(TAG, "SNTP started with %d configured server slot(s)",
             CONFIG_LWIP_SNTP_MAX_SERVERS);
}

static void url_decode(char *value)
{
    char *read = value;
    char *write = value;
    while (*read != '\0') {
        if (*read == '+') {
            *write++ = ' ';
            ++read;
        } else if (*read == '%' && read[1] != '\0' && read[2] != '\0') {
            unsigned int decoded = 0;
            if (sscanf(read + 1, "%2x", &decoded) == 1) {
                *write++ = static_cast<char>(decoded);
                read += 3;
            } else {
                *write++ = *read++;
            }
        } else {
            *write++ = *read++;
        }
    }
    *write = '\0';
}

static bool form_value(char *body, const char *key, char *out, size_t out_len)
{
    const size_t key_len = strlen(key);
    char *cursor = body;
    while (cursor != nullptr && *cursor != '\0') {
        char *next = strchr(cursor, '&');
        if (next != nullptr) {
            *next = '\0';
        }
        if (strncmp(cursor, key, key_len) == 0 && cursor[key_len] == '=') {
            strlcpy(out, cursor + key_len + 1, out_len);
            url_decode(out);
            return true;
        }
        cursor = next != nullptr ? next + 1 : nullptr;
    }
    return false;
}

static esp_err_t portal_get_handler(httpd_req_t *request)
{
    ++s_http_requests;
    static const char page[] =
        "<!doctype html><html><head><meta name='viewport' content='width=device-width'>"
        "<title>AURA setup</title><style>body{font:18px system-ui;max-width:420px;margin:40px auto;"
        "padding:20px;background:#0d1117;color:#f0f6fc}input,button{box-sizing:border-box;width:100%;"
        "padding:14px;margin:8px 0;border-radius:10px;border:1px solid #30363d;background:#161b22;"
        "color:#f0f6fc}button{background:#1f6feb}</style></head><body><h1>AURA Wi-Fi</h1>"
        "<p>Connect the device to a 2.4 GHz network.</p><form method='post' action='/configure'>"
        "<label>Network name</label><input name='ssid' maxlength='32' required>"
        "<label>Password</label><input type='password' name='password' maxlength='64'>"
        "<button type='submit'>Connect</button></form></body></html>";
    ESP_LOGI(TAG, "Portal HTTP GET %s", request->uri);
    httpd_resp_set_type(request, "text/html; charset=utf-8");
    httpd_resp_set_hdr(request, "Cache-Control", "no-store");
    httpd_resp_set_hdr(request, "Connection", "close");
    const esp_err_t result = httpd_resp_send(request, page, HTTPD_RESP_USE_STRLEN);
    if (result != ESP_OK) {
        ++s_http_send_errors;
        s_http_last_error = result;
    }
    ESP_LOGI(TAG, "Portal HTTP response: %s", esp_err_to_name(result));
    const esp_err_t close_result = httpd_sess_trigger_close(request->handle, httpd_req_to_sockfd(request));
    if (close_result != ESP_OK) {
        ++s_http_close_errors;
        s_http_last_error = close_result;
    }
    return result;
}

static esp_err_t portal_post_handler(httpd_req_t *request)
{
    ++s_http_requests;
    // SSID/password bytes may expand to three characters each when URL
    // encoded. Keep enough room for the maximum form values plus field names.
    constexpr size_t FORM_BODY_CAPACITY = 384;
    if (request->content_len <= 0 ||
        request->content_len >= static_cast<int>(FORM_BODY_CAPACITY)) {
        httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "Invalid form");
        return ESP_FAIL;
    }

    char body[FORM_BODY_CAPACITY] = {};
    int received = 0;
    while (received < request->content_len) {
        const int result = httpd_req_recv(request,
                                          body + received,
                                          request->content_len - received);
        if (result <= 0) {
            ++s_http_recv_errors;
            s_http_last_error = result;
            httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Read failed");
            return ESP_FAIL;
        }
        received += result;
    }

    char ssid[33] = {};
    char password[65] = {};
    char parse_copy[FORM_BODY_CAPACITY] = {};
    strlcpy(parse_copy, body, sizeof(parse_copy));
    if (!form_value(parse_copy, "ssid", ssid, sizeof(ssid))) {
        httpd_resp_send_err(request, HTTPD_400_BAD_REQUEST, "SSID required");
        return ESP_FAIL;
    }
    strlcpy(parse_copy, body, sizeof(parse_copy));
    form_value(parse_copy, "password", password, sizeof(password));

    if (!nvs_save_credentials(ssid, password)) {
        httpd_resp_send_err(request, HTTPD_500_INTERNAL_SERVER_ERROR, "Save failed");
        return ESP_FAIL;
    }
    strlcpy(s_saved_ssid, ssid, sizeof(s_saved_ssid));
    strlcpy(s_saved_password, password, sizeof(s_saved_password));
    s_have_credentials = true;

    static const char success[] =
        "<!doctype html><html><meta name='viewport' content='width=device-width'>"
        "<body style='font:18px system-ui;background:#0d1117;color:#f0f6fc;padding:30px'>"
        "<h1>Saved</h1><p>AURA is connecting. You can close this page.</p></body></html>";
    httpd_resp_set_type(request, "text/html");
    const esp_err_t err = httpd_resp_send(request, success, HTTPD_RESP_USE_STRLEN);
    if (err == ESP_OK) {
        xEventGroupSetBits(s_events, CONFIGURED_BIT);
    } else {
        ++s_http_send_errors;
        s_http_last_error = err;
    }
    return err;
}

static void dns_task(void *arg)
{
    const int socket_fd = static_cast<int>(reinterpret_cast<intptr_t>(arg));
    // One extra byte detects oversized UDP datagrams even if recvfrom truncates.
    uint8_t packet[DNS_PACKET_MAX + 1] = {};
    while (true) {
        xEventGroupWaitBits(s_events, PORTAL_ACTIVE_BIT, pdFALSE, pdTRUE, portMAX_DELAY);
        sockaddr_in source = {};
        socklen_t source_len = sizeof(source);
        const int length = recvfrom(socket_fd,
                                    packet,
                                     sizeof(packet),
                                    0,
                                    reinterpret_cast<sockaddr *>(&source),
                                     &source_len);
        const int recv_errno = length < 0 ? errno : 0;
        ++s_dns_polls;
        if (length >= 0) ++s_dns_packets;
        if (length < 0 && recv_errno != EAGAIN && recv_errno != EWOULDBLOCK) {
            ++s_dns_errors;
            s_dns_last_errno = recv_errno;
        }
        if (length < 12 || length > DNS_PACKET_MAX ||
            !(xEventGroupGetBits(s_events) & PORTAL_ACTIVE_BIT)) {
            continue;
        }
        const size_t end = static_cast<size_t>(length);
        ESP_LOGI(TAG, "Portal DNS query: %d bytes", length);
        const auto read_u16 = [&](size_t at) -> uint16_t {
            return (static_cast<uint16_t>(packet[at]) << 8) | packet[at + 1];
        };
        // Only standard, untruncated queries with one self-contained question.
        if ((packet[2] & 0xfa) != 0 || (packet[3] & 0x4f) != 0 ||
            read_u16(4) != 1 || read_u16(6) != 0 || read_u16(8) != 0) {
            continue;
        }
        const auto skip_name = [&](size_t &at, bool compressed) -> bool {
            size_t cursor = at;
            size_t expanded = 0;
            bool jumped = false;
            while (cursor < end && expanded < 255) {
                const uint8_t label = packet[cursor++];
                if ((label & 0xc0) == 0xc0 && compressed) {
                    if (cursor >= end) return false;
                    const size_t target = ((label & 0x3f) << 8) | packet[cursor++];
                    if (target < 12 || target >= cursor - 2) return false;
                    if (!jumped) at = cursor;
                    jumped = true;
                    cursor = target;
                    ++expanded; // Also bounds pointer chains/cycles.
                    continue;
                }
                if (label > 63 || cursor + label > end) return false;
                expanded += 1 + label;
                cursor += label;
                if (label == 0) {
                    if (!jumped) at = cursor;
                    return expanded <= 255;
                }
            }
            return false;
        };
        size_t cursor = 12;
        if (!skip_name(cursor, false) || cursor + 4 > end) continue;
        const bool answer_a = read_u16(cursor) == 1 && read_u16(cursor + 2) == 1;
        cursor += 4;
        const size_t question_end = cursor;
        bool valid = true;
        bool have_opt = false;
        for (uint16_t i = 0; i < read_u16(10); ++i) {
            const size_t name_start = cursor;
            if (!skip_name(cursor, true) || cursor + 10 > end) {
                valid = false;
                break;
            }
            const bool opt = read_u16(cursor) == 41;
            const size_t data_end = cursor + 10 + read_u16(cursor + 8);
            if (data_end > end || (opt && (have_opt || packet[name_start] != 0))) {
                valid = false;
                break;
            }
            cursor += 10;
            if (opt) {
                have_opt = true;
                while (cursor < data_end) {
                    if (cursor + 4 > data_end || cursor + 4 + read_u16(cursor + 2) > data_end) {
                        valid = false;
                        break;
                    }
                    cursor += 4 + read_u16(cursor + 2);
                }
            }
            cursor = data_end;
            if (!valid) break;
        }
        if (!valid || cursor != end) continue;
        packet[2] = 0x84 | (packet[2] & 0x01); // QR, AA, preserve RD; no recursion.
        packet[3] = 0;
        memset(packet + 4, 0, 8);
        packet[5] = 1;
        packet[7] = answer_a ? 1 : 0;
        size_t out = question_end;
        const uint8_t answer[] = {
            0xc0, 0x0c, 0x00, 0x01, 0x00, 0x01,
            0x00, 0x00, 0x00, 0x3c, 0x00, 0x04,
            192, 168, 4, 1,
        };
        if (answer_a) {
            if (out + sizeof(answer) > DNS_PACKET_MAX) continue;
            memcpy(packet + out, answer, sizeof(answer));
            out += sizeof(answer);
        }
        const int sent = sendto(socket_fd,
               packet,
               out,
               0,
               reinterpret_cast<sockaddr *>(&source),
                source_len);
        if (sent < 0) {
            s_dns_last_errno = errno;
            ++s_dns_errors;
        }
        ESP_LOGI(TAG, "Portal DNS response: %d bytes", sent);
    }
}

static bool start_portal()
{
    if (s_httpd == nullptr) {
        httpd_config_t config = HTTPD_DEFAULT_CONFIG();
        // Leave socket capacity for DNS and outbound station traffic. Browsers
        // and captive-portal probes can otherwise occupy every HTTP session.
        config.max_open_sockets = 4;
        config.lru_purge_enable = true;
        config.recv_wait_timeout = 3;
        config.send_wait_timeout = 3;
        config.uri_match_fn = httpd_uri_match_wildcard;
        config.open_fn = portal_socket_open;
        config.close_fn = portal_socket_close;
        if (httpd_start(&s_httpd, &config) != ESP_OK) {
            ESP_LOGE(TAG, "Could not start portal HTTP server");
            return false;
        }
        httpd_uri_t root = {.uri = "/", .method = HTTP_GET, .handler = portal_get_handler, .user_ctx = nullptr};
        httpd_uri_t configure = {.uri = "/configure", .method = HTTP_POST, .handler = portal_post_handler, .user_ctx = nullptr};
        httpd_uri_t wildcard = {.uri = "/*", .method = HTTP_GET, .handler = portal_get_handler, .user_ctx = nullptr};
        if (httpd_register_uri_handler(s_httpd, &root) != ESP_OK ||
            httpd_register_uri_handler(s_httpd, &configure) != ESP_OK ||
            httpd_register_uri_handler(s_httpd, &wildcard) != ESP_OK) {
            ESP_LOGE(TAG, "Could not register portal HTTP handlers");
            httpd_stop(s_httpd);
            s_httpd = nullptr;
            return false;
        }
    }
    if (s_dns_task == nullptr) {
        const int socket_fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
        sockaddr_in address = {};
        address.sin_family = AF_INET;
        address.sin_port = htons(53);
        address.sin_addr.s_addr = htonl(INADDR_ANY);
        struct timeval timeout = {.tv_sec = 1, .tv_usec = 0};
        if (socket_fd < 0 ||
            setsockopt(socket_fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0 ||
            bind(socket_fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) < 0) {
            ESP_LOGE(TAG, "Could not start portal DNS socket: errno=%d", errno);
            if (socket_fd >= 0) close(socket_fd);
            httpd_stop(s_httpd);
            s_httpd = nullptr;
            return false;
        }
        if (xTaskCreate(dns_task, "aura_dns", 3072,
                        reinterpret_cast<void *>(static_cast<intptr_t>(socket_fd)),
                        3, &s_dns_task) != pdPASS) {
            ESP_LOGE(TAG, "Could not create portal DNS worker");
            close(socket_fd);
            httpd_stop(s_httpd);
            s_httpd = nullptr;
            return false;
        }
    }
    xEventGroupSetBits(s_events, PORTAL_ACTIVE_BIT);
    return true;
}

static void stop_portal()
{
    xEventGroupClearBits(s_events, PORTAL_ACTIVE_BIT);
    if (s_httpd != nullptr) {
        httpd_stop(s_httpd);
        s_httpd = nullptr;
    }
}

static bool configure_station()
{
    if (!s_have_credentials) {
        return false;
    }
    wifi_config_t station = {};
    strlcpy(reinterpret_cast<char *>(station.sta.ssid), s_saved_ssid, sizeof(station.sta.ssid));
    strlcpy(reinterpret_cast<char *>(station.sta.password), s_saved_password, sizeof(station.sta.password));
    station.sta.threshold.authmode = s_saved_password[0] == '\0' ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
    station.sta.pmf_cfg.capable = true;
    const esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &station);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not configure station: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

static bool configure_access_point()
{
    wifi_config_t access_point = {};
    strlcpy(reinterpret_cast<char *>(access_point.ap.ssid),
            s_status.setup_ssid,
            sizeof(access_point.ap.ssid));
    access_point.ap.ssid_len = strlen(s_status.setup_ssid);
    // Provisioning deliberately runs as AP-only on a fixed channel.  In
    // APSTA mode a remembered station network can force a channel change
    // while a phone is joining, which some phones report as "unable to join".
    // Use a non-overlapping 2.4 GHz channel.  The previous channel 1 setup
    // AP was immediately beside the remembered channel-3 home network.
    access_point.ap.channel = 6;
    access_point.ap.max_connection = 4;
    if (s_portal_is_open) {
        access_point.ap.authmode = WIFI_AUTH_OPEN;
    } else {
        strlcpy(reinterpret_cast<char *>(access_point.ap.password),
                s_portal_password,
                sizeof(access_point.ap.password));
        access_point.ap.authmode = WIFI_AUTH_WPA2_PSK;
        // Use explicit CCMP, but keep PMF optional. Requiring PMF can prevent
        // some iOS clients from joining otherwise valid WPA2-PSK setup APs.
        access_point.ap.pairwise_cipher = WIFI_CIPHER_TYPE_CCMP;
        access_point.ap.pmf_cfg.capable = true;
        access_point.ap.pmf_cfg.required = false;
    }
    access_point.ap.beacon_interval = 100;

    const esp_err_t err = esp_wifi_set_config(WIFI_IF_AP, &access_point);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not configure setup AP: %s", esp_err_to_name(err));
        return false;
    }
    return true;
}

static bool begin_station_connection(bool keep_setup_ap)
{
    if (!s_enabled || !s_have_credentials) {
        return false;
    }

    // Keep the portal alive while the newly submitted network credentials are
    // being tested.  Once an IP address arrives, the handler switches back to
    // STA-only mode and stops the portal.
    const wifi_mode_t mode = keep_setup_ap ? WIFI_MODE_APSTA : WIFI_MODE_STA;
    const esp_err_t mode_err = esp_wifi_set_mode(mode);
    if (mode_err != ESP_OK) {
        ESP_LOGE(TAG, "Could not enter station mode: %s", esp_err_to_name(mode_err));
        return false;
    }
    if (!configure_station()) {
        return false;
    }

    s_provisioning_requested = false;
    s_retry_count = 0;
    set_state(WIFI_SERVICE_CONNECTING);
    post_wifi_event(WIFI_SERVICE_CONNECTING, "Wi-Fi ...");
    const esp_err_t connect_err = esp_wifi_connect();
    if (connect_err != ESP_OK) {
        ESP_LOGE(TAG, "Could not begin Wi-Fi connection: %s", esp_err_to_name(connect_err));
        return false;
    }
    return true;
}

static void wifi_event_handler(void *, esp_event_base_t base, int32_t event_id, void *event_data)
{
    if (base == WIFI_EVENT && event_id == WIFI_EVENT_AP_START) {
        ESP_LOGI(TAG,
                 "Setup AP started: %s (channel 6, %s)",
                 s_status.setup_ssid,
                 s_portal_is_open ? "open (development only)" : "WPA2");
    } else if (base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STOP) {
        ESP_LOGI(TAG, "Setup AP stopped");
    } else if (base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STACONNECTED) {
        const auto *event = static_cast<wifi_event_ap_staconnected_t *>(event_data);
        ESP_LOGI(TAG, "Phone joined setup AP: " MACSTR ", aid=%d", MAC2STR(event->mac), event->aid);
    } else if (base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STADISCONNECTED) {
        const auto *event = static_cast<wifi_event_ap_stadisconnected_t *>(event_data);
        ESP_LOGI(TAG, "Phone left setup AP: " MACSTR ", aid=%d, reason=%d",
                 MAC2STR(event->mac), event->aid, event->reason);
    } else if (base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        const auto *event = static_cast<wifi_event_sta_disconnected_t *>(event_data);
        ESP_LOGI(TAG, "Station disconnected: reason=%d", event->reason);
        xEventGroupClearBits(s_events, CONNECTED_BIT);
        if (s_provisioning_requested) {
            ESP_LOGI(TAG, "Station disconnected for stable AP-only provisioning");
            return;
        }
        if (!s_enabled) {
            return;
        }
        set_state(WIFI_SERVICE_CONNECTING);
        post_wifi_event(WIFI_SERVICE_CONNECTING, "Wi-Fi ...");
        if (s_enabled && s_have_credentials && s_retry_count < 5) {
            ++s_retry_count;
            esp_wifi_connect();
        } else if (s_enabled) {
            wifi_service_start_provisioning();
        }
    } else if (base == IP_EVENT && event_id == IP_EVENT_AP_STAIPASSIGNED) {
        const auto *event = static_cast<ip_event_ap_staipassigned_t *>(event_data);
        ESP_LOGI(TAG, "Setup AP assigned " IPSTR " to " MACSTR,
                 IP2STR(&event->ip), MAC2STR(event->mac));
    } else if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        const auto *event = static_cast<ip_event_got_ip_t *>(event_data);
        // A station connection can finish just after setup has requested the
        // radio switch to AP-only mode.  This is an old-network event, not a
        // successful setup submission, and must not tear down the portal.
        if (s_provisioning_requested) {
            ESP_LOGI(TAG, "Ignoring stale station IP while setup AP is active");
            return;
        }
    s_provisioning_requested = false;
    s_portal_is_open = false;
        s_retry_count = 0;
        xEventGroupSetBits(s_events, CONNECTED_BIT);
        set_state(WIFI_SERVICE_CONNECTED);
        snprintf(s_status.ip, sizeof(s_status.ip), IPSTR, IP2STR(&event->ip_info.ip));
        strlcpy(s_status.ssid, s_saved_ssid, sizeof(s_status.ssid));
        stop_portal();
        const esp_err_t mode_err = esp_wifi_set_mode(WIFI_MODE_STA);
        if (mode_err != ESP_OK) {
            ESP_LOGW(TAG, "Could not leave setup AP: %s", esp_err_to_name(mode_err));
        }
        start_time_sync();
        post_wifi_event(WIFI_SERVICE_CONNECTED, "Wi-Fi OK");
        ESP_LOGI(TAG, "Connected to %s at %s", s_saved_ssid, s_status.ip);
    }
}

static void wifi_control_task(void *)
{
    while (true) {
        xEventGroupWaitBits(s_events,
                            CONFIGURED_BIT,
                            pdTRUE,
                            pdFALSE,
                            portMAX_DELAY);
        // Let the HTTP success response reach the phone before APSTA can change channel.
        vTaskDelay(pdMS_TO_TICKS(500));
        if (!s_enabled || !s_have_credentials) {
            continue;
        }
        if (!begin_station_connection(true)) {
            wifi_service_start_provisioning();
        }
    }
}

}  // namespace

bool wifi_service_start(const WifiServiceConfig *cfg)
{
    if (s_started) {
        return true;
    }
    s_cfg.connect_timeout_ms = cfg != nullptr && cfg->connect_timeout_ms > 0
                                   ? cfg->connect_timeout_ms
                                   : DEFAULT_CONNECT_TIMEOUT_MS;
    s_cfg.task_stack_bytes = cfg != nullptr && cfg->task_stack_bytes > 0 ? cfg->task_stack_bytes : 4096;
    s_cfg.task_priority = cfg != nullptr && cfg->task_priority > 0 ? cfg->task_priority : 4;
    strlcpy(s_portal_password,
            cfg != nullptr && cfg->portal_password != nullptr && cfg->portal_password[0] != '\0'
                ? cfg->portal_password
                : DEFAULT_PORTAL_PASSWORD,
            sizeof(s_portal_password));

    s_events = xEventGroupCreate();
    s_mutex = xSemaphoreCreateMutex();
    if (s_events == nullptr || s_mutex == nullptr) {
        return false;
    }

    ensure_device_identity(cfg != nullptr ? cfg->device_secret : nullptr);
    s_have_credentials =
        nvs_load_string("aura_wifi", "ssid", s_saved_ssid, sizeof(s_saved_ssid));
    if (s_have_credentials) {
        nvs_load_string("aura_wifi", "password", s_saved_password, sizeof(s_saved_password));
    }

    ESP_ERROR_CHECK(esp_netif_init());
    esp_err_t event_loop_result = esp_event_loop_create_default();
    if (event_loop_result != ESP_OK && event_loop_result != ESP_ERR_INVALID_STATE) {
        return false;
    }
    s_sta_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif = esp_netif_create_default_wifi_ap();
    if (s_sta_netif == nullptr || s_ap_netif == nullptr) {
        ESP_LOGE(TAG, "Could not create Wi-Fi interfaces");
        return false;
    }
    // Configure DHCP before Wi-Fi starts the AP interface's DHCP server.
    esp_netif_ip_info_t ap_ip = {};
    esp_netif_dns_info_t dns = {};
    uint8_t offer_dns = 1;
    esp_err_t dns_err = esp_netif_get_ip_info(s_ap_netif, &ap_ip);
    if (dns_err == ESP_OK) {
        dns.ip.type = ESP_IPADDR_TYPE_V4;
        dns.ip.u_addr.ip4 = ap_ip.gw;
        dns_err = esp_netif_set_dns_info(s_ap_netif, ESP_NETIF_DNS_MAIN, &dns);
    }
    if (dns_err == ESP_OK) {
        dns_err = esp_netif_dhcps_option(s_ap_netif, ESP_NETIF_OP_SET,
                                        ESP_NETIF_DOMAIN_NAME_SERVER, &offer_dns, sizeof(offer_dns));
    }
    if (dns_err != ESP_OK) {
        ESP_LOGE(TAG, "Could not advertise setup DNS: %s", esp_err_to_name(dns_err));
        return false;
    }
    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&init) != ESP_OK) {
        return false;
    }
    if (esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, nullptr) != ESP_OK ||
        esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, nullptr) != ESP_OK) {
        ESP_LOGE(TAG, "Could not register Wi-Fi/IP event handlers");
        return false;
    }
    if (xTaskCreate(wifi_control_task,
                    "wifi_control",
                    s_cfg.task_stack_bytes,
                    nullptr,
                    s_cfg.task_priority,
                    nullptr) != pdPASS) {
        return false;
    }
    s_started = true;
    return true;
}

bool wifi_service_set_enabled(bool enabled)
{
    if (!s_started) {
        return false;
    }
    if (enabled == s_enabled) {
        return true;
    }
    if (!enabled) {
        s_enabled = false;
        s_provisioning_requested = false;
        stop_portal();
        xEventGroupClearBits(s_events, CONNECTED_BIT);
        esp_wifi_disconnect();
        esp_wifi_stop();
        set_state(WIFI_SERVICE_DISABLED);
        post_wifi_event(WIFI_SERVICE_DISABLED, "Wi-Fi off");
        return true;
    }

    // Do not briefly start the remembered station network when the device
    // has no usable credentials.  Provisioning configures and starts a clean
    // AP-only radio instance itself.
    if (!s_have_credentials) {
        return wifi_service_start_provisioning();
    }

    s_enabled = true;

    const wifi_mode_t mode = s_have_credentials ? WIFI_MODE_STA : WIFI_MODE_AP;
    const esp_err_t mode_err = esp_wifi_set_mode(mode);
    if (mode_err != ESP_OK) {
        ESP_LOGE(TAG, "Could not enable Wi-Fi: %s", esp_err_to_name(mode_err));
        set_state(WIFI_SERVICE_ERROR);
        return false;
    }
    if (esp_wifi_start() != ESP_OK) {
        set_state(WIFI_SERVICE_ERROR);
        return false;
    }
    return s_have_credentials ? wifi_service_reconnect() : wifi_service_start_provisioning();
}

bool wifi_service_wait_connected(TickType_t timeout)
{
    if (s_events == nullptr) {
        return false;
    }
    const EventBits_t bits = xEventGroupWaitBits(s_events,
                                                 CONNECTED_BIT,
                                                 pdFALSE,
                                                 pdTRUE,
                                                 timeout);
    return (bits & CONNECTED_BIT) != 0;
}

bool wifi_service_wait_time_synced(TickType_t timeout)
{
    if (wifi_service_time_is_synced()) {
        return true;
    }
    if (s_events == nullptr) {
        return false;
    }
    const EventBits_t bits = xEventGroupWaitBits(s_events,
                                                 TIME_SYNCED_BIT,
                                                 pdFALSE,
                                                 pdTRUE,
                                                 timeout);
    return (bits & TIME_SYNCED_BIT) != 0 && wifi_service_time_is_synced();
}

bool wifi_service_get_status(WifiServiceStatus *out_status)
{
    if (out_status == nullptr || s_mutex == nullptr) {
        return false;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    *out_status = s_status;
    xSemaphoreGive(s_mutex);
    if (out_status->state == WIFI_SERVICE_CONNECTED) {
        wifi_ap_record_t ap = {};
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            out_status->rssi = ap.rssi;
        }
    }
    return true;
}

void wifi_service_print_diagnostics(void)
{
    wifi_mode_t mode = WIFI_MODE_NULL;
    wifi_sta_list_t stations = {};
    const esp_err_t mode_result = esp_wifi_get_mode(&mode);
    const esp_err_t stations_result = esp_wifi_ap_get_sta_list(&stations);
    const bool portal_active = s_events != nullptr &&
        (xEventGroupGetBits(s_events) & PORTAL_ACTIVE_BIT) != 0;
    printf("Wi-Fi runtime: mode=%d (0=null 1=STA 2=AP 3=APSTA) query=%s "
           "ap_clients=%d query=%s portal_active=%d\n",
           mode_result == ESP_OK ? (int)mode : -1, esp_err_to_name(mode_result),
           stations_result == ESP_OK ? (int)stations.num : -1,
           esp_err_to_name(stations_result), (int)portal_active);
    printf("Portal totals: opened=%u closed=%u requests=%u "
           "send_errors=%u recv_errors=%u close_queue_errors=%u last_http_result=%d\n",
           s_http_opened.load(), s_http_closed.load(), s_http_requests.load(),
           s_http_send_errors.load(), s_http_recv_errors.load(),
           s_http_close_errors.load(), s_http_last_error.load());
    printf("DNS totals: recv_returns=%u datagrams=%u socket_errors=%u last_errno=%d\n",
           s_dns_polls.load(), s_dns_packets.load(), s_dns_errors.load(), s_dns_last_errno.load());
    time_t now = 0;
    time(&now);
    printf("Clock: unix=%lld valid=%d sntp_enabled=%d sntp_status=%d\n",
           (long long)now,
           (int)wifi_service_time_is_synced(),
           (int)esp_sntp_enabled(),
           (int)esp_sntp_get_sync_status());
}

bool wifi_service_reconnect(void)
{
    if (!s_enabled || !s_have_credentials) {
        return false;
    }
    if (s_status.state == WIFI_SERVICE_CONNECTING) {
        return true;
    }
    stop_portal();
    return begin_station_connection(false);
}

bool wifi_service_forget_network(void)
{
    nvs_handle_t handle = 0;
    if (nvs_open("aura_wifi", NVS_READWRITE, &handle) == ESP_OK) {
        nvs_erase_all(handle);
        nvs_commit(handle);
        nvs_close(handle);
    }
    s_saved_ssid[0] = '\0';
    s_saved_password[0] = '\0';
    s_have_credentials = false;
    return wifi_service_start_provisioning();
}

static bool start_provisioning(bool open_portal)
{
    if (!s_started) {
        return false;
    }
    const bool must_start_wifi = !s_enabled;
    s_enabled = true;
    s_portal_is_open = open_portal;
    s_provisioning_requested = true;
    s_retry_count = 0;
    xEventGroupClearBits(s_events, CONNECTED_BIT);
    set_state(WIFI_SERVICE_PROVISIONING);

    // Stop using the remembered network before bringing up setup. The AP now
    // remains on channel 6 until new credentials have been saved.
    if (!must_start_wifi) {
        const esp_err_t disconnect_err = esp_wifi_disconnect();
        if (disconnect_err != ESP_OK && disconnect_err != ESP_ERR_WIFI_NOT_CONNECT) {
            ESP_LOGW(TAG, "Station disconnect before setup: %s", esp_err_to_name(disconnect_err));
        }
    }
    const esp_err_t mode_err = esp_wifi_set_mode(WIFI_MODE_AP);
    if (mode_err != ESP_OK || !configure_access_point()) {
        ESP_LOGE(TAG,
                 "Could not configure setup AP: mode=%s, config=%s",
                 esp_err_to_name(mode_err),
                 mode_err == ESP_OK ? "failed" : "not attempted");
        set_state(WIFI_SERVICE_ERROR);
        post_wifi_event(WIFI_SERVICE_ERROR, "Wi-Fi setup failed");
        return false;
    }
    if (must_start_wifi) {
        const esp_err_t start_err = esp_wifi_start();
        if (start_err != ESP_OK) {
            ESP_LOGE(TAG, "Could not start setup AP: %s", esp_err_to_name(start_err));
            set_state(WIFI_SERVICE_ERROR);
            post_wifi_event(WIFI_SERVICE_ERROR, "Wi-Fi setup failed");
            return false;
        }
    }
    char setup[128] = {};
    snprintf(setup,
             sizeof(setup),
             "Setup %s / %s / 192.168.4.1",
             s_status.setup_ssid,
             s_portal_is_open ? "open" : s_portal_password);
    post_wifi_event(WIFI_SERVICE_PROVISIONING, setup);
    if (!start_portal()) {
        set_state(WIFI_SERVICE_ERROR);
        post_wifi_event(WIFI_SERVICE_ERROR, "Wi-Fi setup failed");
        return false;
    }
    return true;
}

bool wifi_service_start_provisioning(void)
{
    // This prototype uses an open setup AP for maximum phone compatibility.
    // The portal is only reachable from the local setup network.
    return start_provisioning(true);
}

bool wifi_service_start_open_provisioning(void)
{
    return start_provisioning(true);
}

const char *wifi_service_device_id(void)
{
    return s_device_id;
}

const char *wifi_service_device_secret(void)
{
    return s_device_secret;
}

bool wifi_service_time_is_synced(void)
{
    time_t now = 0;
    time(&now);
    return now > 1700000000;
}
