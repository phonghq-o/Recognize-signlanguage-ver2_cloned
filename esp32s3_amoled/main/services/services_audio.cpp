#include "services_audio.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/portmacro.h"
#include "esp_log.h"

#include "drivers_es8311.h"

static const char *TAG = "AUDIO_SERVICE";

#if (portNUM_PROCESSORS > 1)
static constexpr BaseType_t AUDIO_TASK_CORE = 1;
#else
static constexpr BaseType_t AUDIO_TASK_CORE = 0;
#endif
extern const uint8_t pcm_0_free_start[] asm("_binary_0_Free_pcm_start");
extern const uint8_t pcm_0_free_end[]   asm("_binary_0_Free_pcm_end");
extern const uint8_t pcm_1_hold_start[] asm("_binary_1_Hold_pcm_start");
extern const uint8_t pcm_1_hold_end[]   asm("_binary_1_Hold_pcm_end");
extern const uint8_t pcm_2_happy_start[] asm("_binary_2_Happy_pcm_start");
extern const uint8_t pcm_2_happy_end[]   asm("_binary_2_Happy_pcm_end");
extern const uint8_t pcm_3_hello_start[] asm("_binary_3_Hello_pcm_start");
extern const uint8_t pcm_3_hello_end[]   asm("_binary_3_Hello_pcm_end");
extern const uint8_t pcm_4_i_start[] asm("_binary_4_I_pcm_start");
extern const uint8_t pcm_4_i_end[]   asm("_binary_4_I_pcm_end");
extern const uint8_t pcm_5_meet_start[] asm("_binary_5_Meet_pcm_start");
extern const uint8_t pcm_5_meet_end[]   asm("_binary_5_Meet_pcm_end");
extern const uint8_t pcm_6_name_start[] asm("_binary_6_Name_pcm_start");
extern const uint8_t pcm_6_name_end[]   asm("_binary_6_Name_pcm_end");
extern const uint8_t pcm_7_you_start[] asm("_binary_7_You_pcm_start");
extern const uint8_t pcm_7_you_end[]   asm("_binary_7_You_pcm_end");
extern const uint8_t pcm_8_thank_you_start[] asm("_binary_8_Thank_you_pcm_start");
extern const uint8_t pcm_8_thank_you_end[]   asm("_binary_8_Thank_you_pcm_end");
extern const uint8_t pcm_9_good_bye_start[] asm("_binary_9_Good_bye_pcm_start");
extern const uint8_t pcm_9_good_bye_end[]   asm("_binary_9_Good_bye_pcm_end");

typedef struct {
    const char *name;
    const uint8_t *start;
    const uint8_t *end;
} AudioPcmAsset;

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

static const size_t s_pcm_asset_count = sizeof(s_pcm_assets) / sizeof(s_pcm_assets[0]);
static AudioServiceConfig s_cfg = {};
static portMUX_TYPE s_audio_mux = portMUX_INITIALIZER_UNLOCKED;
static size_t s_requested_index = 0;
static bool s_switch_requested = false;

static void audio_task(void *arg) {
    (void)arg;

    size_t current_index = s_pcm_asset_count;
    const AudioPcmAsset *asset = nullptr;
    const uint8_t *pcm_ptr = nullptr;
    size_t pcm_total_size = 0;
    size_t bytes_preloaded = 0;
    size_t stream_offset = 0;
    uint32_t loop_count = 0;
    uint32_t chunk_count = 0;
    TickType_t last_report_tick = xTaskGetTickCount();
    uint32_t bytes_in_report_window = 0;

    while (true) {
        bool do_switch = false;
        size_t next_index = current_index;
        portENTER_CRITICAL(&s_audio_mux);
        if (s_switch_requested) {
            next_index = s_requested_index;
            s_switch_requested = false;
            do_switch = (next_index != current_index);
        }
        portEXIT_CRITICAL(&s_audio_mux);

        if (do_switch) {
            if (next_index == s_pcm_asset_count) {
                asset = nullptr;
                pcm_ptr = nullptr;
                pcm_total_size = 0;
                current_index = next_index;
                loop_count = 0;
                chunk_count = 0;
                bytes_in_report_window = 0;
                last_report_tick = xTaskGetTickCount();
                ESP_LOGI(TAG, "Audio stopped");
            } else if (next_index >= s_pcm_asset_count) {
                ESP_LOGW(TAG, "PCM index out of range: %u", (unsigned)next_index);
            } else {
                const AudioPcmAsset *next_asset = &s_pcm_assets[next_index];
                const size_t next_total = static_cast<size_t>(next_asset->end - next_asset->start);
                size_t next_preloaded = 0;

                if (next_total == 0) {
                    ESP_LOGW(TAG, "%s.pcm is empty", next_asset->name);
                } else if (!audio_codec_driver_preload_pcm(next_asset->start, next_total, &next_preloaded)) {
                    ESP_LOGW(TAG, "I2S preload failed for %s.pcm", next_asset->name);
                } else {
                    asset = next_asset;
                    current_index = next_index;
                    pcm_total_size = next_total;
                    pcm_ptr = next_asset->start + next_preloaded;
                    if (pcm_ptr >= next_asset->end) {
                        pcm_ptr = next_asset->start;
                    }
                    stream_offset = static_cast<size_t>(pcm_ptr - next_asset->start);
                    bytes_preloaded = next_preloaded;
                    loop_count = 0;
                    chunk_count = 0;
                    bytes_in_report_window = 0;
                    last_report_tick = xTaskGetTickCount();

                    ESP_LOGI(TAG,
                             "Start playing %s.pcm (%u bytes), preloaded=%u, start_offset=%u",
                             asset->name,
                             (unsigned)pcm_total_size,
                             (unsigned)bytes_preloaded,
                             (unsigned)stream_offset);
                }
            }
        }

        if (asset == nullptr || pcm_ptr == nullptr || pcm_total_size == 0) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        size_t chunk_size = static_cast<size_t>(asset->end - pcm_ptr);

        if (!audio_codec_driver_play_pcm(pcm_ptr, chunk_size, portMAX_DELAY)) {
            ESP_LOGW(TAG, "Audio PCM transfer failed");
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        chunk_count++;
        bytes_in_report_window += (uint32_t)chunk_size;

        pcm_ptr += chunk_size;
        stream_offset += chunk_size;
        if (pcm_ptr >= asset->end) {
            pcm_ptr = asset->start;
            stream_offset = 0;
            loop_count++;
            //ESP_LOGI(TAG, "PCM loop completed: loop=%u", (unsigned)loop_count);
            vTaskDelay(pdMS_TO_TICKS(1000));
        }

        TickType_t now_tick = xTaskGetTickCount();
        TickType_t elapsed_ticks = now_tick - last_report_tick;
        if (elapsed_ticks >= pdMS_TO_TICKS(1000)) {
            AudioPlaybackStats stats = {};
            audio_codec_driver_get_playback_stats(&stats);

            uint32_t elapsed_ms = (uint32_t)(elapsed_ticks * portTICK_PERIOD_MS);
            uint32_t rate_bps = (elapsed_ms > 0) ? (bytes_in_report_window * 1000U / elapsed_ms) : 0;

            ESP_LOGI(TAG,
                     "I2S process: chunk=%u offset=%u/%u rate=%u B/s preloaded=%u write_calls=%u write_fail=%u",
                     (unsigned)chunk_count,
                     (unsigned)stream_offset,
                     (unsigned)pcm_total_size,
                     (unsigned)rate_bps,
                     (unsigned)stats.preload_bytes,
                     (unsigned)stats.total_write_calls,
                     (unsigned)stats.total_write_failures);

            bytes_in_report_window = 0;
            last_report_tick = now_tick;
        }
    }
}

bool audio_service_play_index(int index) {
    if (index <= 0) {
        portENTER_CRITICAL(&s_audio_mux);
        s_requested_index = s_pcm_asset_count;
        s_switch_requested = true;
        portEXIT_CRITICAL(&s_audio_mux);
        return true;
    }
    if ((size_t)index >= s_pcm_asset_count) {
        return false;
    }
    portENTER_CRITICAL(&s_audio_mux);
    s_requested_index = (size_t)index;
    s_switch_requested = true;
    portEXIT_CRITICAL(&s_audio_mux);
    return true;
}

bool audio_service_start(const AudioServiceConfig *cfg) {
    if (cfg == nullptr || cfg->frame_bytes == 0) {
        return false;
    }

    s_cfg = *cfg;

    BaseType_t ok = xTaskCreatePinnedToCore(
        audio_task,
        "audio_service_task",
        s_cfg.task_stack_bytes,
        nullptr,
        s_cfg.task_priority,
        nullptr,
        AUDIO_TASK_CORE);

    return ok == pdPASS;
}
