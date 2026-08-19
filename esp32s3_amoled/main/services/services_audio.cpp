#include "services_audio.h"

#include <cstring>

#include "drivers_es8311.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/task.h"

static const char *TAG = "AUDIO_SERVICE";

#if (portNUM_PROCESSORS > 1)
static constexpr BaseType_t AUDIO_TASK_CORE = 1;
#else
static constexpr BaseType_t AUDIO_TASK_CORE = 0;
#endif

extern const uint8_t pcm_0_free_start[] asm("_binary_0_Free_pcm_start");
extern const uint8_t pcm_0_free_end[] asm("_binary_0_Free_pcm_end");
extern const uint8_t pcm_1_hold_start[] asm("_binary_1_Hold_pcm_start");
extern const uint8_t pcm_1_hold_end[] asm("_binary_1_Hold_pcm_end");
extern const uint8_t pcm_2_happy_start[] asm("_binary_2_Happy_pcm_start");
extern const uint8_t pcm_2_happy_end[] asm("_binary_2_Happy_pcm_end");
extern const uint8_t pcm_3_hello_start[] asm("_binary_3_Hello_pcm_start");
extern const uint8_t pcm_3_hello_end[] asm("_binary_3_Hello_pcm_end");
extern const uint8_t pcm_4_i_start[] asm("_binary_4_I_pcm_start");
extern const uint8_t pcm_4_i_end[] asm("_binary_4_I_pcm_end");
extern const uint8_t pcm_5_meet_start[] asm("_binary_5_Meet_pcm_start");
extern const uint8_t pcm_5_meet_end[] asm("_binary_5_Meet_pcm_end");
extern const uint8_t pcm_6_name_start[] asm("_binary_6_Name_pcm_start");
extern const uint8_t pcm_6_name_end[] asm("_binary_6_Name_pcm_end");
extern const uint8_t pcm_7_you_start[] asm("_binary_7_You_pcm_start");
extern const uint8_t pcm_7_you_end[] asm("_binary_7_You_pcm_end");
extern const uint8_t pcm_8_thank_you_start[] asm("_binary_8_Thank_you_pcm_start");
extern const uint8_t pcm_8_thank_you_end[] asm("_binary_8_Thank_you_pcm_end");
extern const uint8_t pcm_9_good_bye_start[] asm("_binary_9_Good_bye_pcm_start");
extern const uint8_t pcm_9_good_bye_end[] asm("_binary_9_Good_bye_pcm_end");

typedef struct {
    const char *name;
    const uint8_t *start;
    const uint8_t *end;
} AudioPcmAsset;

typedef struct {
    uint8_t count;
    uint8_t indices[AUDIO_MAX_SEQUENCE_WORDS];
} AudioSequence;

static const AudioPcmAsset s_pcm_assets[] = {
    {"0_Free", pcm_0_free_start, pcm_0_free_end},
    {"1_Hold", pcm_1_hold_start, pcm_1_hold_end},
    {"2_Happy", pcm_2_happy_start, pcm_2_happy_end},
    {"3_Hello", pcm_3_hello_start, pcm_3_hello_end},
    {"4_I", pcm_4_i_start, pcm_4_i_end},
    {"5_Meet", pcm_5_meet_start, pcm_5_meet_end},
    {"6_Name", pcm_6_name_start, pcm_6_name_end},
    {"7_You", pcm_7_you_start, pcm_7_you_end},
    {"8_Thank_you", pcm_8_thank_you_start, pcm_8_thank_you_end},
    {"9_Good_bye", pcm_9_good_bye_start, pcm_9_good_bye_end},
};

static constexpr size_t PCM_ASSET_COUNT = sizeof(s_pcm_assets) / sizeof(s_pcm_assets[0]);
static AudioServiceConfig s_cfg = {};
static portMUX_TYPE s_audio_mux = portMUX_INITIALIZER_UNLOCKED;
static AudioSequence s_requested_sequence = {};
static bool s_sequence_pending = false;
static TaskHandle_t s_task = nullptr;

static bool take_pending_sequence(AudioSequence *out)
{
    bool pending = false;
    portENTER_CRITICAL(&s_audio_mux);
    if (s_sequence_pending) {
        *out = s_requested_sequence;
        s_sequence_pending = false;
        pending = true;
    }
    portEXIT_CRITICAL(&s_audio_mux);
    return pending;
}

static bool play_asset_once(uint8_t index)
{
    if (index == 0 || index >= PCM_ASSET_COUNT) {
        return false;
    }
    const AudioPcmAsset &asset = s_pcm_assets[index];
    const size_t total = static_cast<size_t>(asset.end - asset.start);
    size_t preloaded = 0;
    if (total == 0 ||
        !audio_codec_driver_preload_pcm(asset.start, total, &preloaded)) {
        ESP_LOGW(TAG, "Could not preload %s.pcm", asset.name);
        return false;
    }
    const size_t bounded_preload = preloaded < total ? preloaded : total;
    const size_t remaining = total - bounded_preload;
    if (remaining > 0 &&
        !audio_codec_driver_play_pcm(asset.start + bounded_preload,
                                     remaining,
                                     portMAX_DELAY)) {
        ESP_LOGW(TAG, "Could not play %s.pcm", asset.name);
        return false;
    }
    ESP_LOGI(TAG, "Played %s.pcm (%u bytes)", asset.name, (unsigned)total);
    vTaskDelay(pdMS_TO_TICKS(40));
    return true;
}

static void audio_task(void *)
{
    AudioSequence active = {};
    while (true) {
        AudioSequence incoming = {};
        if (take_pending_sequence(&incoming)) {
            active = incoming;
        }
        if (active.count == 0) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        uint8_t position = 0;
        while (position < active.count) {
            if (take_pending_sequence(&incoming)) {
                active = incoming;
                position = 0;
                continue;
            }
            play_asset_once(active.indices[position]);
            ++position;
        }
        active.count = 0;
    }
}

bool audio_service_play_sequence(const uint8_t *indices, size_t count)
{
    if (s_task == nullptr || (count > 0 && indices == nullptr) ||
        count > AUDIO_MAX_SEQUENCE_WORDS) {
        return false;
    }
    AudioSequence sequence = {};
    sequence.count = static_cast<uint8_t>(count);
    if (count > 0) {
        memcpy(sequence.indices, indices, count);
    }
    portENTER_CRITICAL(&s_audio_mux);
    s_requested_sequence = sequence;
    s_sequence_pending = true;
    portEXIT_CRITICAL(&s_audio_mux);
    return true;
}

bool audio_service_play_index(int index)
{
    if (index <= 0) {
        audio_service_stop();
        return s_task != nullptr;
    }
    if (static_cast<size_t>(index) >= PCM_ASSET_COUNT) {
        return false;
    }
    const uint8_t value = static_cast<uint8_t>(index);
    return audio_service_play_sequence(&value, 1);
}

void audio_service_stop(void)
{
    (void)audio_service_play_sequence(nullptr, 0);
}

bool audio_service_start(const AudioServiceConfig *cfg)
{
    if (s_task != nullptr) {
        return true;
    }
    if (cfg == nullptr || cfg->frame_bytes == 0) {
        return false;
    }
    s_cfg = *cfg;
    const BaseType_t result = xTaskCreatePinnedToCore(
        audio_task,
        "audio_service_task",
        s_cfg.task_stack_bytes,
        nullptr,
        s_cfg.task_priority,
        &s_task,
        AUDIO_TASK_CORE);
    if (result != pdPASS) {
        s_task = nullptr;
        return false;
    }
    return true;
}
