#include "services_debug_console.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>

#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_dev.h"
#include "esp_vfs_usb_serial_jtag.h"
#include "mbedtls/base64.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "services_chat.h"
#include "services_lcd.h"
#include "services_radio_mode.h"
#include "services_speech.h"
#include "services_sd_animation_assets.h"
#include "services_utterance.h"
#include "services_wifi.h"
#include "services_audio.h"
#include "drivers_es8311.h"

namespace {

static const char *TAG = "AURA_CONSOLE";
static constexpr size_t COMMAND_MAX = 384;
static constexpr size_t SD_UPLOAD_MAX_BYTES = 32 * 1024;
static constexpr size_t SD_JPEG_UPLOAD_MAX_BYTES = SD_JPEG_FRAME_MAX_BYTES;
/* 252 is divisible by three and encodes to 336 Base64 characters, keeping a
 * complete upload line below COMMAND_MAX. */
static constexpr size_t SD_UPLOAD_CHUNK_BYTES = 252;
static TaskHandle_t s_task = nullptr;
static constexpr int64_t SD_UPLOAD_IDLE_US = 5000000;
static bool s_skip_lf = false;

/* Normalize CRLF across command/payload boundaries, preserving a non-LF byte. */
static int console_byte()
{
    int value = getchar();
    if (value == EOF) { clearerr(stdin); return EOF; }
    if (s_skip_lf) {
        s_skip_lf = false;
        if (value == '\n') return EOF;
    }
    if (value == '\r') { s_skip_lf = true; return '\n'; }
    return value;
}

static int upload_byte()
{
    const int64_t started = esp_timer_get_time();
    do {
        const int value = console_byte();
        if (value != EOF) return value;
        vTaskDelay(1);
    } while (esp_timer_get_time() - started < SD_UPLOAD_IDLE_US);
    return EOF;
}

static bool remove_checked(const char *path)
{
    if (remove(path) == 0 || errno == ENOENT) return true;
    printf("ERROR remove %s (errno=%d)\n", path, errno);
    return false;
}

static bool replace_upload(const char *temporary, const char *final_path)
{
    char backup[80] = {};
    const char *dot = strrchr(final_path, '.');
    if (dot == nullptr) return false;
    const char *leaf = strrchr(final_path, '/');
    if (leaf != nullptr && strncmp(leaf + 1, "CLIP.", 5) == 0) {
        /* CLIP.TXT and CLIP.AUR must never share a recovery file. */
        snprintf(backup, sizeof(backup), "%.*s/CLIP%s.BAK",
                 (int)(leaf - final_path), final_path, dot + 1);
    } else {
        snprintf(backup, sizeof(backup), "%.*s.BAK", (int)(dot - final_path), final_path);
    }
    struct stat info;
    bool final_exists = stat(final_path, &info) == 0;
    if (!final_exists && errno != ENOENT) {
        printf("ERROR stat %s (errno=%d)\n", final_path, errno);
        return false;
    }
    if (!final_exists) {
        /* Recover an interrupted prior replacement before starting another. */
        if (rename(backup, final_path) == 0) final_exists = true;
        else if (errno != ENOENT) {
            printf("ERROR restore %s (errno=%d)\n", backup, errno);
            return false;
        }
    }
    if (final_exists) {
        if (!remove_checked(backup)) return false;
        if (rename(final_path, backup) != 0) {
            printf("ERROR backup %s (errno=%d)\n", final_path, errno);
            return false;
        }
    }
    if (rename(temporary, final_path) != 0) {
        const int install_errno = errno;
        if (final_exists && rename(backup, final_path) != 0)
            printf("ERROR restore failed; retained %s (errno=%d)\n", backup, errno);
        printf("ERROR install failed; retained %s (errno=%d)\n", temporary, install_errno);
        return false;
    }
    /* Cleanup failure is recoverable: the installed file and backup both remain. */
    if (final_exists && !remove_checked(backup))
        printf("WARNING installed asset; backup cleanup pending\n");
    return true;
}

static uint32_t fnv1a_update(uint32_t value, const uint8_t *data, size_t length)
{
    for (size_t index = 0; index < length; ++index) {
        value ^= data[index];
        value *= 16777619U;
    }
    return value;
}

static bool valid_sd_asset_name(const char *name)
{
    if (name == nullptr || name[0] == '\0' || strlen(name) >= SD_ANIMATION_NAME_MAX) {
        return false;
    }
    for (const char *cursor = name; *cursor != '\0'; ++cursor) {
        const unsigned char value = static_cast<unsigned char>(*cursor);
        if (!(std::isalnum(value) || value == '_' || value == '-')) {
            return false;
        }
    }
    return true;
}

static bool valid_jpeg_leaf(const char *leaf)
{
    if (leaf == nullptr) {
        return false;
    }
    if (strcmp(leaf, "CLIP.TXT") == 0 || strcmp(leaf, "CLIP.AUR") == 0) {
        return true;
    }
    return strlen(leaf) == 8 && leaf[0] == 'F' &&
           std::isdigit(static_cast<unsigned char>(leaf[1])) &&
           std::isdigit(static_cast<unsigned char>(leaf[2])) &&
           std::isdigit(static_cast<unsigned char>(leaf[3])) &&
           strcmp(leaf + 4, ".JPG") == 0;
}

class SdStorageGuard {
public:
    SdStorageGuard() : locked_(sd_animation_assets_lock()) {}
    ~SdStorageGuard()
    {
        if (locked_) {
            sd_animation_assets_unlock();
        }
    }
    bool locked() const { return locked_; }

private:
    SdStorageGuard(const SdStorageGuard &) = delete;
    SdStorageGuard &operator=(const SdStorageGuard &) = delete;
    bool locked_;
};

static bool ensure_directory(const char *path)
{
    if (mkdir(path, 0775) == 0) return true;
    if (errno == EEXIST) {
        struct stat info;
        if (stat(path, &info) == 0 && S_ISDIR(info.st_mode)) return true;
    }
    printf("\nERROR could not create %s (errno=%d)\n", path, errno);
    return false;
}

static bool receive_base64_file(FILE *file,
                                const char *temporary_path,
                                size_t expected_size,
                                uint32_t expected_hash,
                                uint32_t *out_hash)
{
    uint8_t buffer[SD_UPLOAD_CHUNK_BYTES] = {};
    uint8_t encoded[(SD_UPLOAD_CHUNK_BYTES / 3) * 4 + 1] = {};
    uint32_t hash = 2166136261U;
    size_t received = 0;
    printf("\nREADY %u %u\n", (unsigned)expected_size,
           (unsigned)SD_UPLOAD_CHUNK_BYTES);
    fflush(stdout);
    while (received < expected_size) {
        const size_t wanted = std::min(sizeof(buffer), expected_size - received);
        const size_t encoded_length = ((wanted + 2U) / 3U) * 4U;
        size_t encoded_used = 0;
        while (encoded_used < encoded_length) {
            const int value = upload_byte();
            if (value == EOF) {
                fclose(file);
                remove_checked(temporary_path);
                printf("\nERROR upload inactivity timeout (5000 ms)\n");
                return false;
            }
            encoded[encoded_used++] = static_cast<uint8_t>(value);
        }
        const int terminator = upload_byte();
        size_t decoded = 0;
        if (terminator != '\n' ||
            mbedtls_base64_decode(buffer, sizeof(buffer), &decoded,
                                  encoded, encoded_length) != 0 ||
            decoded != wanted) {
            fclose(file);
            remove_checked(temporary_path);
            printf("\nERROR invalid Base64 chunk or 5000 ms inactivity timeout\n");
            return false;
        }
        if (fwrite(buffer, 1, decoded, file) != decoded) {
            fclose(file);
            remove_checked(temporary_path);
            printf("\nERROR SD write failed\n");
            return false;
        }
        hash = fnv1a_update(hash, buffer, decoded);
        received += decoded;
        printf("ACK %u\n", (unsigned)received);
        fflush(stdout);
    }
    const bool flushed = fflush(file) == 0 && fsync(fileno(file)) == 0;
    const int close_result = fclose(file);
    if (!flushed || close_result != 0 || hash != expected_hash) {
        remove_checked(temporary_path);
        printf("ERROR verify failed size=%u hash=%08x expected=%08x\n",
               (unsigned)received, (unsigned)hash, (unsigned)expected_hash);
        return false;
    }
    if (out_hash != nullptr) {
        *out_hash = hash;
    }
    return true;
}

static void receive_sd_jpeg_file(const char *argument)
{
    char clip[SD_JPEG_CLIP_NAME_MAX] = {};
    char leaf[13] = {};
    unsigned expected_size = 0;
    unsigned expected_hash = 0;
    if (sscanf(argument, "%8s %12s %u %x", clip, leaf,
               &expected_size, &expected_hash) != 4 ||
        !valid_sd_asset_name(clip) || strlen(clip) >= SD_JPEG_CLIP_NAME_MAX ||
        !valid_jpeg_leaf(leaf) || expected_size == 0 ||
        expected_size > (strcmp(leaf, "CLIP.AUR") == 0
                             ? SD_AURA_CONTAINER_MAX_BYTES
                             : SD_JPEG_UPLOAD_MAX_BYTES)) {
        printf("\nERROR syntax: sd put <clip> <CLIP.AUR|CLIP.TXT|F000.JPG> "
               "<1..2MiB bytes> <fnv1a-hex>\n");
        return;
    }
    if (!sd_animation_assets_mount(true, nullptr)) {
        printf("\nERROR SD unavailable or busy\n");
        return;
    }
    SdStorageGuard storage_guard;
    if (!storage_guard.locked()) {
        printf("\nERROR SD storage is busy\n");
        return;
    }
    if (!ensure_directory("/sdcard/ASL")) return;
    char clip_path[48] = {};
    snprintf(clip_path, sizeof(clip_path), "/sdcard/ASL/%s", clip);
    if (!ensure_directory(clip_path)) {
        return;
    }
    char temporary_path[64] = {};
    char final_path[64] = {};
    snprintf(temporary_path, sizeof(temporary_path), "%s/UPLD.TMP", clip_path);
    snprintf(final_path, sizeof(final_path), "%s/%s", clip_path, leaf);
    FILE *file = fopen(temporary_path, "wb");
    if (file == nullptr) {
        printf("\nERROR could not create JPEG upload file (errno=%d)\n", errno);
        return;
    }
    uint32_t hash = 0;
    if (!receive_base64_file(file, temporary_path, expected_size,
                             expected_hash, &hash)) {
        return;
    }
    if (!replace_upload(temporary_path, final_path)) {
        return;
    }
    printf("STORED %s/%s %u %08x\n", clip, leaf,
           expected_size, (unsigned)hash);
}

static void check_sd_jpeg_file(const char *argument)
{
    char clip[SD_JPEG_CLIP_NAME_MAX] = {};
    char leaf[13] = {};
    unsigned expected_size = 0;
    unsigned expected_hash = 0;
    if (sscanf(argument, "%8s %12s %u %x", clip, leaf,
               &expected_size, &expected_hash) != 4 ||
        !valid_sd_asset_name(clip) || strlen(clip) >= SD_JPEG_CLIP_NAME_MAX ||
        !valid_jpeg_leaf(leaf)) {
        printf("\nMISS invalid-request\n");
        return;
    }
    if (!sd_animation_assets_mount(true, nullptr)) {
        printf("\nMISS sd-unavailable-or-busy\n");
        return;
    }
    SdStorageGuard storage_guard;
    if (!storage_guard.locked()) {
        printf("\nMISS sd-busy\n");
        return;
    }
    char path[64] = {};
    snprintf(path, sizeof(path), "/sdcard/ASL/%s/%s", clip, leaf);
    FILE *file = fopen(path, "rb");
    if (file == nullptr) {
        printf("\nMISS %s/%s\n", clip, leaf);
        return;
    }
    uint8_t buffer[512] = {};
    uint32_t hash = 2166136261U;
    size_t total = 0;
    for (;;) {
        const size_t actual = fread(buffer, 1, sizeof(buffer), file);
        if (actual > 0) {
            hash = fnv1a_update(hash, buffer, actual);
            total += actual;
        }
        if (actual < sizeof(buffer)) {
            break;
        }
    }
    const bool no_read_error = !ferror(file);
    const int close_result = fclose(file);
    const bool read_ok = no_read_error && close_result == 0;
    if (read_ok && total == expected_size && hash == expected_hash) {
        printf("\nMATCH %s/%s\n", clip, leaf);
    } else {
        printf("\nMISS %s/%s\n", clip, leaf);
    }
}

static void receive_sd_skeletal_asset(const char *argument)
{
    char name[SD_ANIMATION_NAME_MAX] = {};
    unsigned expected_size = 0;
    unsigned expected_hash = 0;
    if (sscanf(argument, "%23s %u %x", name, &expected_size, &expected_hash) != 3 ||
        !valid_sd_asset_name(name) || expected_size == 0 ||
        expected_size > SD_UPLOAD_MAX_BYTES) {
        printf("\nERROR upload syntax: sd upload <name> <1..32768 bytes> <fnv1a-hex>\n");
        return;
    }
    if (!sd_animation_assets_mount(true, nullptr)) {
        printf("\nERROR SD unavailable or busy\n");
        return;
    }
    SdStorageGuard storage_guard;
    if (!storage_guard.locked()) {
        printf("\nERROR SD storage is busy\n");
        return;
    }

    char temporary_path[64] = {};
    char final_path[64] = {};
    snprintf(temporary_path, sizeof(temporary_path), "/sdcard/%s.tmp", name);
    snprintf(final_path, sizeof(final_path), "/sdcard/%s.skl", name);
    FILE *file = fopen(temporary_path, "wb");
    if (file == nullptr) {
        printf("\nERROR could not create temporary SD file\n");
        return;
    }
    uint32_t hash = 0;
    if (!receive_base64_file(file, temporary_path, expected_size, expected_hash, &hash) ||
        !replace_upload(temporary_path, final_path)) return;
    printf("STORED %s.skl %u %08x\n", name, expected_size, (unsigned)hash);
}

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
           "  sd ls [dir]        List files on microSD (default /sdcard)\n"
           "  sd purge-old       Purge any legacy .ani files from microSD\n"
           "  sd animate <name>  Play /sdcard/<name>.skl SignAvatars ASL clip\n"
           "  sd asl <name>      Play /sdcard/<name>.skl SignAvatars ASL clip\n"
           "  sd upload <name> <bytes> <fnv>  Receive a .skl file over USB\n"
           "  sd put <clip> <file> <bytes> <fnv>  Receive CLIP.AUR/JPEG asset\n"
           "  sd check <clip> <file> <bytes> <fnv> Verify/resume an upload\n"
           "  backend <url>      Set runtime /v1/chat/turn endpoint\n"
           "  speech-backend <url> Set runtime /v1/speech/interpret endpoint\n"
           "  listen start       Start microphone recording\n"
           "  listen stop        Stop, upload, and interpret recording\n"
           "  wifi setup         Start the secure captive portal\n"
           "  wifi setup open    Start open setup (development recovery only)\n"
           "  wifi reconnect     Reconnect saved Wi-Fi\n"
           "  status             Show Wi-Fi, heap, portal, and backend state\n"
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
    // Total heap can hide internal RAM pressure behind free PSRAM.
    multi_heap_info_t internal = {};
    multi_heap_info_t psram = {};
    heap_caps_get_info(&internal, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    heap_caps_get_info(&psram, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    printf("\nHeap bytes: internal free=%u largest=%u min=%u; "
           "PSRAM free=%u largest=%u min=%u\n",
           (unsigned)internal.total_free_bytes, (unsigned)internal.largest_free_block,
           (unsigned)internal.minimum_free_bytes, (unsigned)psram.total_free_bytes,
           (unsigned)psram.largest_free_block, (unsigned)psram.minimum_free_bytes);
    wifi_service_print_diagnostics();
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
    } else if (command_starts_with(line, "sd animate", &argument) ||
               command_starts_with(line, "sd asl", &argument)) {
        ChatUiEvent event = {};
        event.type = CHAT_UI_EVENT_PLAY_SD_SKELETAL_ANIMATION;
        event.state = CHAT_UI_ANIMATING;
        strlcpy(event.text, argument, sizeof(event.text));
        printf("\nSD SignAvatars ASL %s: %s\n",
               lcd_service_post_chat_event(&event) ? "queued" : "queue failed",
               argument);
    } else if (command_starts_with(line, "sd upload", &argument)) {
        receive_sd_skeletal_asset(argument);
    } else if (command_starts_with(line, "sd put", &argument)) {
        receive_sd_jpeg_file(argument);
    } else if (command_starts_with(line, "sd check", &argument)) {
        check_sd_jpeg_file(argument);
    } else if (command_is(line, "sd mount")) {
        uint32_t mount_ms = 0;
        printf("\nSD mount %s (%u ms).\n",
               sd_animation_assets_mount(true, &mount_ms) ? "ready" : "failed",
               (unsigned)mount_ms);
    } else if (command_starts_with(line, "sd ls", &argument)) {
        sd_animation_assets_list_files(argument);
    } else if (command_is(line, "sd ls")) {
        sd_animation_assets_list_files(nullptr);
    } else if (command_is(line, "sd purge-old")) {
        int purged = sd_animation_assets_purge_old_ani_files();
        printf("\nSD purge-old: %d legacy file(s) deleted.\n", purged);
    } else if (command_is(line, "sd purge-skl")) {
        int purged = sd_animation_assets_purge_skeletal_files();
        printf("\nSD purge-skl: %d skeletal file(s) deleted.\n", purged);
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
        const SpeechRecordingResult result = speech_service_begin_recording();
        const char *message = result == SPEECH_RECORDING_STARTED
                                  ? "recording started"
                                  : result == SPEECH_RECORDING_UNAVAILABLE
                                        ? "service unavailable"
                                        : result == SPEECH_RECORDING_QUEUE_FULL
                                              ? "command queue full"
                                              : "is busy";
        printf("\nMicrophone %s.\n", message);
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
    } else if (command_starts_with(line, "audio play", &argument)) {
        int id = atoi(argument);
        bool ok = audio_service_play_index(id);
        printf("\nAudio play %d: %s\n", id, ok ? "started" : "failed");
    } else if (command_starts_with(line, "audio vol", &argument)) {
        int vol = atoi(argument);
        bool ok = audio_codec_driver_set_volume(vol);
        printf("\nVolume set to %d: %s\n", vol, ok ? "ok" : "failed");
    } else if (command_is(line, "audio status")) {
        AudioPlaybackStats stats = {};
        audio_codec_driver_get_playback_stats(&stats);
        printf("\nAudio: vol=%d init=%d tx_preload=%d preload_bytes=%u write_calls=%u write_bytes=%u failures=%u\n",
               audio_codec_driver_get_volume(),
               stats.initialized ? 1 : 0,
               stats.tx_preloaded ? 1 : 0,
               (unsigned)stats.preload_bytes,
               (unsigned)stats.total_write_calls,
               (unsigned)stats.total_write_bytes,
               (unsigned)stats.total_write_failures);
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
    const int flags = fcntl(fileno(stdin), F_GETFL, 0);
    if (flags < 0 || fcntl(fileno(stdin), F_SETFL, flags | O_NONBLOCK) < 0) {
        ESP_LOGE(TAG, "Nonblocking console input required for upload timeout");
        vTaskDelete(nullptr);
        return;
    }
    print_help();
    print_prompt();

    char line[COMMAND_MAX] = {};
    size_t used = 0;
    while (true) {
        const int value = console_byte();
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
#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    /* The ROM/VFS polling path has only the USB endpoint FIFO behind it. A
     * Base64 frame chunk can overrun that FIFO whenever higher-priority audio
     * or inference work preempts this task. Install the interrupt-driven
     * driver so one complete 337-byte wire chunk is buffered losslessly. */
    usb_serial_jtag_driver_config_t usb_config = {
        .tx_buffer_size = 1024,
        .rx_buffer_size = 2048,
    };
    const esp_err_t usb_result = usb_serial_jtag_driver_install(&usb_config);
    if (usb_result == ESP_OK || usb_result == ESP_ERR_INVALID_STATE) {
        esp_vfs_usb_serial_jtag_use_driver();
        /* Leave CR untouched so console_byte can normalize CRLF exactly once. */
        esp_vfs_dev_usb_serial_jtag_set_rx_line_endings(ESP_LINE_ENDINGS_LF);
        ESP_LOGI(TAG, "Buffered USB serial transport enabled");
    } else {
        ESP_LOGE(TAG, "Could not buffer USB serial transport: %s",
                 esp_err_to_name(usb_result));
        return false;
    }
#endif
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
