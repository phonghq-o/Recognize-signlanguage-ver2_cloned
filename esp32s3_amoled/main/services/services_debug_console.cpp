#include "services_debug_console.h"

#include <cctype>
#include <cstdio>
#include <cstring>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "services_chat.h"
#include "services_lcd.h"
#include "services_radio_mode.h"
#include "services_speech.h"
#include "services_sd_animation_assets.h"
#include "services_utterance.h"
#include "services_wifi.h"

namespace {

static const char *TAG = "AURA_CONSOLE";
static constexpr size_t COMMAND_MAX = 384;
static TaskHandle_t s_task = nullptr;

static void print_prompt()
{
    printf("\naura> ");
    fflush(stdout);
}

static void print_help()
{
    printf("\nAURA serial chat test commands:\n"
           "  send <words>       Submit synthetic gesture words\n"
           "  animate <words>    Play supported signs without the backend\n"
           "  sd mount           Mount the FAT32 microSD card and report timing\n"
           "  sd seed            Create /sdcard/demo.ani for the timing test\n"
           "  sd animate <name>  Load /sdcard/<name>.ani and play it\n"
           "  backend <url>      Set runtime /v1/chat/turn endpoint\n"
           "  speech-backend <url> Set runtime /v1/speech/interpret endpoint\n"
           "  listen start       Start microphone recording\n"
           "  listen stop        Stop, upload, and interpret recording\n"
           "  wifi setup         Start the secure captive portal\n"
           "  wifi setup open    Start open setup (development recovery only)\n"
           "  wifi reconnect     Reconnect saved Wi-Fi\n"
           "  status             Show Wi-Fi, chat, and backend state\n"
           "  auth               Show development device credentials\n"
           "  stop               Cancel the active response\n"
           "  retry              Retry the last utterance\n"
           "  clear              Clear composer and chat history\n"
           "  help               Show this command list\n");
}

static bool command_is(const char *input, const char *command)
{
    const size_t command_len = strlen(command);
    if (strlen(input) != command_len) {
        return false;
    }
    for (size_t i = 0; i < command_len; ++i) {
        if (std::tolower(static_cast<unsigned char>(input[i])) != command[i]) {
            return false;
        }
    }
    return true;
}

static bool command_starts_with(const char *input, const char *prefix, const char **argument)
{
    const size_t prefix_len = strlen(prefix);
    for (size_t i = 0; i < prefix_len; ++i) {
        if (input[i] == '\0' ||
            std::tolower(static_cast<unsigned char>(input[i])) != prefix[i]) {
            return false;
        }
    }
    if (input[prefix_len] != ' ') {
        return false;
    }
    const char *value = input + prefix_len + 1;
    while (*value == ' ') {
        ++value;
    }
    if (*value == '\0') {
        return false;
    }
    *argument = value;
    return true;
}

static void print_status()
{
    WifiServiceStatus wifi = {};
    char backend[256] = {};
    char speech_backend[256] = {};
    wifi_service_get_status(&wifi);
    chat_service_get_backend_url(backend, sizeof(backend));
    speech_service_get_backend_url(speech_backend, sizeof(speech_backend));
    printf("\nDevice:  %s\n"
           "Wi-Fi:  state=%d ssid=%s ip=%s rssi=%d\n"
           "Setup:  %s at 192.168.4.1\n"
           "Chat:   %s\n"
           "Chat backend:   %s\n"
           "Speech backend: %s\n"
           "Listen: %s\n",
           wifi_service_device_id(),
           static_cast<int>(wifi.state),
           wifi.ssid[0] != '\0' ? wifi.ssid : "--",
           wifi.ip[0] != '\0' ? wifi.ip : "--",
           static_cast<int>(wifi.rssi),
           wifi.setup_ssid[0] != '\0' ? wifi.setup_ssid : "--",
           chat_service_is_busy() ? "busy" : "idle",
           backend,
           speech_backend,
           speech_service_is_recording() ? "recording" :
               (speech_service_is_busy() ? "processing" : "idle"));
}

static void handle_command(char *line)
{
    while (*line == ' ' || *line == '\t') {
        ++line;
    }
    size_t len = strlen(line);
    while (len > 0 && (line[len - 1] == ' ' || line[len - 1] == '\t')) {
        line[--len] = '\0';
    }
    if (line[0] == '\0') {
        return;
    }

    const char *argument = nullptr;
    if (command_starts_with(line, "send", &argument)) {
        utterance_service_set_enabled(true);
        if (!radio_mode_enter_chat()) {
            printf("\nERROR: Could not enable Wi-Fi chat mode.\n");
        } else if (utterance_service_submit_debug_text(argument)) {
            printf("\nQueued: %s\n", argument);
        } else {
            printf("\nERROR: Prompt is busy, empty, over 32 words, or has a word over 19 bytes.\n");
        }
    } else if (command_starts_with(line, "animate", &argument)) {
        ChatUiEvent event = {};
        event.type = CHAT_UI_EVENT_PLAY_ANIMATION;
        event.state = CHAT_UI_READY;
        strlcpy(event.text, argument, sizeof(event.text));
        printf("\nAnimation %s: %s\n",
               lcd_service_post_chat_event(&event) ? "queued" : "queue failed",
               argument);
    } else if (command_starts_with(line, "sd animate", &argument)) {
        ChatUiEvent event = {};
        event.type = CHAT_UI_EVENT_PLAY_SD_ANIMATION;
        event.state = CHAT_UI_ANIMATING;
        strlcpy(event.text, argument, sizeof(event.text));
        printf("\nSD animation %s: %s\n",
               lcd_service_post_chat_event(&event) ? "queued" : "queue failed",
               argument);
    } else if (command_is(line, "sd mount")) {
        uint32_t mount_ms = 0;
        printf("\nSD mount %s (%u ms).\n",
               sd_animation_assets_mount(true, &mount_ms) ? "ready" : "failed",
               (unsigned)mount_ms);
    } else if (command_is(line, "sd seed")) {
        uint32_t write_ms = 0;
        printf("\nSD demo asset %s (%u ms).\n",
               sd_animation_assets_seed_demo(&write_ms) ? "written" : "write failed",
               (unsigned)write_ms);
    } else if (command_starts_with(line, "backend", &argument)) {
        if (chat_service_set_backend_url(argument)) {
            printf("\nBackend set for this boot: %s\n", argument);
        } else {
            printf("\nERROR: Use http(s)://host/.../v1/chat/turn while chat is idle.\n");
        }
    } else if (command_starts_with(line, "speech-backend", &argument)) {
        if (speech_service_set_backend_url(argument)) {
            printf("\nSpeech backend set for this boot: %s\n", argument);
        } else {
            printf("\nERROR: Use http(s)://host/.../v1/speech/interpret while speech is idle.\n");
        }
    } else if (command_is(line, "listen start")) {
        radio_mode_enter_chat();
        printf("\nMicrophone %s.\n",
               speech_service_begin_recording() ? "recording started" : "is busy");
    } else if (command_is(line, "listen stop")) {
        printf("\nMicrophone %s.\n",
               speech_service_finish_recording() ? "recording stopped; upload queued" : "was not recording");
    } else if (command_is(line, "wifi setup open")) {
        if (wifi_service_start_open_provisioning()) {
            WifiServiceStatus status = {};
            wifi_service_get_status(&status);
            printf("\nJoin open network %s and open http://192.168.4.1\n", status.setup_ssid);
        } else {
            printf("\nERROR: Could not start open Wi-Fi setup.\n");
        }
    } else if (command_is(line, "wifi setup")) {
        if (wifi_service_start_provisioning()) {
            WifiServiceStatus status = {};
            wifi_service_get_status(&status);
            printf("\nJoin %s and open http://192.168.4.1\n", status.setup_ssid);
        } else {
            printf("\nERROR: Could not start Wi-Fi setup.\n");
        }
    } else if (command_is(line, "wifi reconnect")) {
        wifi_service_set_enabled(true);
        printf("\nWi-Fi reconnect %s.\n", wifi_service_reconnect() ? "started" : "failed; run wifi setup");
    } else if (command_is(line, "status")) {
        print_status();
    } else if (command_is(line, "auth")) {
        printf("\nDEVELOPMENT CREDENTIALS - do not use this command in production\n"
               "Device ID:     %s\n"
               "Device secret: %s\n",
               wifi_service_device_id(),
               wifi_service_device_secret());
    } else if (command_is(line, "stop")) {
        chat_service_cancel();
        speech_service_cancel();
        printf("\nCancellation requested.\n");
    } else if (command_is(line, "retry")) {
        printf("\nRetry %s.\n", chat_service_retry_last() ? "queued" : "not available");
    } else if (command_is(line, "clear")) {
        chat_service_cancel();
        speech_service_cancel();
        chat_service_clear_history();
        utterance_service_clear();
        printf("\nConversation cleared.\n");
    } else if (command_is(line, "help")) {
        print_help();
    } else {
        printf("\nUnknown command. Type help.\n");
    }
}

static void console_task(void *)
{
    setvbuf(stdin, nullptr, _IONBF, 0);
    print_help();
    print_prompt();

    char line[COMMAND_MAX] = {};
    size_t used = 0;
    while (true) {
        const int value = getchar();
        if (value == EOF) {
            clearerr(stdin);
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        const char character = static_cast<char>(value);
        if (character == '\r' || character == '\n') {
            if (used > 0) {
                line[used] = '\0';
                handle_command(line);
                used = 0;
                line[0] = '\0';
            }
            print_prompt();
        } else if (character == '\b' || static_cast<unsigned char>(character) == 0x7f) {
            if (used > 0) {
                --used;
            }
        } else if (std::isprint(static_cast<unsigned char>(character)) && used < sizeof(line) - 1) {
            line[used++] = character;
        }
    }
}

}  // namespace

bool debug_console_service_start(void)
{
    if (s_task != nullptr) {
        return true;
    }
    if (xTaskCreate(console_task,
                    "aura_console",
                    6144,
                    nullptr,
                    2,
                    &s_task) != pdPASS) {
        ESP_LOGE(TAG, "Could not create serial test console");
        return false;
    }
    ESP_LOGW(TAG, "Development serial chat console enabled");
    return true;
}
