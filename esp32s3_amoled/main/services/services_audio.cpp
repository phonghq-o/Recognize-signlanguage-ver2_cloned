#include "services_audio.h"

#include <cstring>

#include "drivers_es8311.h"
#include "esp_heap_caps.h"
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
static constexpr uint32_t PCM_ASSET_SAMPLE_RATE = 24000;
static constexpr uint32_t CODEC_SAMPLE_RATE = 16000;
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

static int16_t *convert_asset_to_codec_pcm(const AudioPcmAsset &asset,
                                           size_t *out_bytes)
{
    *out_bytes = 0;
    const size_t source_bytes = static_cast<size_t>(asset.end - asset.start);
    if (source_bytes < 4 || source_bytes % sizeof(int16_t) != 0) {
        return nullptr;
    }
    const size_t source_samples = source_bytes / sizeof(int16_t);
    const size_t output_frames = source_samples * CODEC_SAMPLE_RATE /
                                 PCM_ASSET_SAMPLE_RATE;
    if (output_frames == 0 || output_frames > SIZE_MAX / (2U * sizeof(int16_t))) {
        return nullptr;
    }
    const size_t output_bytes = output_frames * 2U * sizeof(int16_t);
    auto *output = static_cast<int16_t *>(
        heap_caps_malloc(output_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (output == nullptr) {
        ESP_LOGE(TAG, "No PSRAM for converted PCM (%u bytes)", (unsigned)output_bytes);
        return nullptr;
    }

    const auto *source = reinterpret_cast<const int16_t *>(asset.start);
    for (size_t frame = 0; frame < output_frames; ++frame) {
        // 24 kHz -> 16 kHz uses source position frame * 3/2. Odd
        // destination frames are halfway between adjacent source samples.
        const size_t position_twice = frame * 3U;
        const size_t source_index = position_twice / 2U;
        int32_t sample = source[source_index];
        if ((position_twice & 1U) != 0 && source_index + 1U < source_samples) {
            sample = (sample + source[source_index + 1U]) / 2;
        }
        output[frame * 2U] = static_cast<int16_t>(sample);
        output[frame * 2U + 1U] = static_cast<int16_t>(sample);
    }
    *out_bytes = output_bytes;
    return output;
}

static bool play_asset_once(uint8_t index)
{
    if (index == 0 || index >= PCM_ASSET_COUNT) {
        return false;
    }
    const AudioPcmAsset &asset = s_pcm_assets[index];
    size_t total = 0;
    int16_t *codec_pcm = convert_asset_to_codec_pcm(asset, &total);
    size_t preloaded = 0;
    if (codec_pcm == nullptr ||
        !audio_codec_driver_preload_pcm(reinterpret_cast<const uint8_t *>(codec_pcm),
                                        total,
                                        &preloaded)) {
        ESP_LOGW(TAG, "Could not preload %s.pcm", asset.name);
        heap_caps_free(codec_pcm);
        return false;
    }
    const size_t bounded_preload = preloaded < total ? preloaded : total;
    const size_t remaining = total - bounded_preload;
    if (remaining > 0 &&
        !audio_codec_driver_play_pcm(reinterpret_cast<const uint8_t *>(codec_pcm) + bounded_preload,
                                     remaining,
                                     portMAX_DELAY)) {
        ESP_LOGW(TAG, "Could not play %s.pcm", asset.name);
        heap_caps_free(codec_pcm);
        return false;
    }
    ESP_LOGI(TAG,
             "Played %s.pcm (%u source bytes -> %u codec bytes)",
             asset.name,
             (unsigned)(asset.end - asset.start),
             (unsigned)total);
    heap_caps_free(codec_pcm);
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
