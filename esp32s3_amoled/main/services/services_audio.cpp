#include "services_audio.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "drivers_es8311.h"

static const char *TAG = "AUDIO_SERVICE";

#if (portNUM_PROCESSORS > 1)
static constexpr BaseType_t AUDIO_TASK_CORE = 1;
#else
static constexpr BaseType_t AUDIO_TASK_CORE = 0;
#endif

extern const uint8_t music_pcm_start[] asm("_binary_canon_pcm_start");
extern const uint8_t music_pcm_end[]   asm("_binary_canon_pcm_end");

static AudioServiceConfig s_cfg = {};

static void audio_task(void *arg) {
    (void)arg;

    const uint8_t *pcm_ptr = music_pcm_start;
    const size_t pcm_total_size = static_cast<size_t>(music_pcm_end - music_pcm_start);
    size_t bytes_preloaded = 0;
    size_t stream_offset = 0;
    uint32_t loop_count = 0;
    uint32_t chunk_count = 0;
    TickType_t last_report_tick = xTaskGetTickCount();
    uint32_t bytes_in_report_window = 0;

    if (pcm_total_size == 0) {
        ESP_LOGE(TAG, "canon.pcm is empty");
        vTaskDelete(nullptr);
    }

    if (!audio_codec_driver_preload_pcm(music_pcm_start, pcm_total_size, &bytes_preloaded)) {
        ESP_LOGE(TAG, "I2S preload failed, stop audio task");
        vTaskDelete(nullptr);
    }

    pcm_ptr = music_pcm_start + bytes_preloaded;
    if (pcm_ptr >= music_pcm_end) {
        pcm_ptr = music_pcm_start;
    }
    stream_offset = static_cast<size_t>(pcm_ptr - music_pcm_start);

    ESP_LOGI(TAG,
             "Start playing canon.pcm (%u bytes), preloaded=%u, start_offset=%u",
             static_cast<unsigned>(pcm_total_size),
             static_cast<unsigned>(bytes_preloaded),
             static_cast<unsigned>(stream_offset));

    while (true) {
        size_t chunk_size = static_cast<size_t>(music_pcm_end - pcm_ptr);

        if (!audio_codec_driver_play_pcm(pcm_ptr, chunk_size, portMAX_DELAY)) {
            ESP_LOGW(TAG, "Audio PCM transfer failed");
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        chunk_count++;
        bytes_in_report_window += (uint32_t)chunk_size;

        pcm_ptr += chunk_size;
        stream_offset += chunk_size;
        if (pcm_ptr >= music_pcm_end) {
            pcm_ptr = music_pcm_start;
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

            // ESP_LOGI(TAG,
            //          "I2S process: chunk=%u offset=%u/%u rate=%u B/s preloaded=%u write_calls=%u write_fail=%u",
            //          (unsigned)chunk_count,
            //          (unsigned)stream_offset,
            //          (unsigned)pcm_total_size,
            //          (unsigned)rate_bps,
            //          (unsigned)stats.preload_bytes,
            //          (unsigned)stats.total_write_calls,
            //          (unsigned)stats.total_write_failures);

            bytes_in_report_window = 0;
            last_report_tick = now_tick;
        }
    }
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
