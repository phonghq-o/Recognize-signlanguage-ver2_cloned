#include "sign_animation_pipeline.h"

#include <string.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <errno.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_jpeg_dec.h"

#include "freertos/queue.h"
#include "freertos/task.h"

#define PIPELINE_TAG "SIGN_PIPELINE"
#define PIPELINE_STAGE_WIDTH 320
#define PIPELINE_STAGE_HEIGHT 220
#define PIPELINE_RGB565_BYTES (PIPELINE_STAGE_WIDTH * PIPELINE_STAGE_HEIGHT * 2U)
#define PIPELINE_RAW_SLOTS 2
#define PIPELINE_RAW_BYTES SD_JPEG_FRAME_MAX_BYTES
#define PIPELINE_CORE 0
#define PIPELINE_RETRY_TICKS pdMS_TO_TICKS(20)

_Static_assert((PIPELINE_RGB565_BYTES % 16U) == 0U,
               "RGB565 frame size must preserve decoder alignment");

typedef struct {
    uint32_t generation;
    uint8_t clip_index;
    uint16_t frame_index;
    uint32_t logical_index;
    uint8_t slot;
    size_t bytes;
    uint32_t read_ms;
    SdJpegAnimationManifest manifest;
} RawFrameMessage;

typedef struct {
    char clip_names[SIGN_ANIMATION_PIPELINE_MAX_CLIPS][SD_JPEG_CLIP_NAME_MAX];
    uint8_t clip_count;
    uint8_t first_clip;
    uint32_t generation;
} PipelineRequest;

static uint8_t *s_raw_buffers[PIPELINE_RAW_SLOTS] = {};
static uint8_t *s_rgb_buffers[SIGN_ANIMATION_PIPELINE_RGB_SLOTS] = {};

static QueueHandle_t s_request_queue = NULL;
static QueueHandle_t s_raw_free_queue = NULL;
static QueueHandle_t s_raw_ready_queue = NULL;
static QueueHandle_t s_rgb_free_queue = NULL;
static QueueHandle_t s_rgb_ready_queue = NULL;
static QueueHandle_t s_error_queue = NULL;
static TaskHandle_t s_worker_task = NULL;
static TaskHandle_t s_decoder_task = NULL;
static _Atomic uint32_t s_requested_generation = 0;
static bool s_started = false;

static bool generation_is_current(uint32_t generation)
{
    return generation == atomic_load(&s_requested_generation);
}

static void *aligned_spiram_alloc(size_t size)
{
    return heap_caps_aligned_alloc(64, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static bool queue_send_while_current(QueueHandle_t queue,
                                     const void *item,
                                     uint32_t generation)
{
    while (generation_is_current(generation)) {
        if (xQueueSend(queue, item, PIPELINE_RETRY_TICKS) == pdTRUE) {
            return true;
        }
    }
    return false;
}

static void publish_error(uint32_t generation,
                          uint8_t clip_index,
                          uint16_t frame_index,
                          SignAnimationPipelineErrorCode code)
{
    if (!generation_is_current(generation) || s_error_queue == NULL) {
        return;
    }
    SignAnimationPipelineError error = {
        .generation = generation,
        .clip_index = clip_index,
        .frame_index = frame_index,
        .code = code,
    };
    /* Never evict a future clip's terminal error while the UI plays earlier clips. */
    (void)queue_send_while_current(s_error_queue, &error, generation);
}

static void release_raw_slot(uint8_t slot)
{
    if (slot < PIPELINE_RAW_SLOTS && s_raw_free_queue != NULL) {
        (void)xQueueSend(s_raw_free_queue, &slot, 0);
    }
}

static void release_rgb_slot(uint8_t slot)
{
    if (slot < SIGN_ANIMATION_PIPELINE_RGB_SLOTS && s_rgb_free_queue != NULL) {
        (void)xQueueSend(s_rgb_free_queue, &slot, 0);
    }
}

static bool decode_frame(const RawFrameMessage *raw,
                         uint8_t *output,
                         uint32_t *decode_ms)
{
    if (raw == NULL || output == NULL || raw->slot >= PIPELINE_RAW_SLOTS ||
        raw->bytes == 0 || raw->bytes > PIPELINE_RAW_BYTES) {
        return false;
    }

    /* esp_new_jpeg owns its bounded decoder context for this frame. The frame
     * pools are the only application-sized buffers; output is aligned for
     * ESP32-S3 SIMD access. Closing each context releases its internal DMA
     * allocations so the SDMMC reader can continue using its bounce buffer. */
    jpeg_dec_config_t config = DEFAULT_JPEG_DEC_CONFIG();
    config.output_type = JPEG_PIXEL_FORMAT_RGB565_BE;
    jpeg_dec_handle_t decoder = NULL;
    jpeg_dec_io_t io = {
        .inbuf = s_raw_buffers[raw->slot],
        .inbuf_len = (int)raw->bytes,
        .inbuf_remain = 0,
        .outbuf = NULL,
        .out_size = 0,
    };
    const int64_t started_us = esp_timer_get_time();
    jpeg_dec_header_info_t header = {};
    int output_size = 0;
    jpeg_error_t result = jpeg_dec_open(&config, &decoder);
    if (result == JPEG_ERR_OK) {
        result = jpeg_dec_parse_header(decoder, &io, &header);
    }
    if (result == JPEG_ERR_OK &&
        (header.width != PIPELINE_STAGE_WIDTH || header.height != PIPELINE_STAGE_HEIGHT)) {
        result = JPEG_ERR_INVALID_PARAM;
    }
    if (result == JPEG_ERR_OK) {
        result = jpeg_dec_get_outbuf_len(decoder, &output_size);
    }
    if (result == JPEG_ERR_OK && output_size != (int)PIPELINE_RGB565_BYTES) {
        result = JPEG_ERR_INVALID_PARAM;
    }
    if (result == JPEG_ERR_OK) {
        io.outbuf = output;
        io.out_size = output_size;
        result = jpeg_dec_process(decoder, &io);
    }
    if (decoder != NULL) {
        const jpeg_error_t close_result = jpeg_dec_close(decoder);
        if (result == JPEG_ERR_OK) {
            result = close_result;
        }
    }
    *decode_ms = (uint32_t)((esp_timer_get_time() - started_us) / 1000);
    if (result != JPEG_ERR_OK) {
        ESP_LOGW(PIPELINE_TAG,
                 "JPEG decoder returned %d after %u ms",
                 (int)result,
                 (unsigned)*decode_ms);
    } else if (*decode_ms > 20U) {
        ESP_LOGW(PIPELINE_TAG,
                 "JPEG decode exceeded 20 ms: %u ms",
                 (unsigned)*decode_ms);
    }
    return result == JPEG_ERR_OK;
}

static void sign_anim_worker_task(void *arg)
{
    (void)arg;
    (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    for (;;) {
        PipelineRequest request = {};
        if (xQueueReceive(s_request_queue, &request, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (request.clip_count == 0 ||
            !generation_is_current(request.generation)) {
            continue;
        }

        for (uint8_t clip_index = request.first_clip;
             clip_index < request.clip_count && generation_is_current(request.generation);
             ++clip_index) {
            const char *clip_name = request.clip_names[clip_index];
            SdJpegClipReader reader = {};
            uint32_t open_ms = 0;
            const int64_t retry_deadline_us = esp_timer_get_time() + 5000000LL;
            bool opened = false;
            while (generation_is_current(request.generation)) {
                errno = 0;
                opened = sd_animation_assets_open_clip(clip_name, &reader, &open_ms);
                if (opened || errno != EBUSY || esp_timer_get_time() >= retry_deadline_us) break;
                vTaskDelay(PIPELINE_RETRY_TICKS);
            }
            if (!opened) {
                publish_error(request.generation, clip_index, 0, SIGN_ANIMATION_PIPELINE_ERROR_OPEN);
                continue;
            }
            if (reader.manifest.frame_count == 0 ||
                reader.manifest.width != PIPELINE_STAGE_WIDTH ||
                reader.manifest.height != PIPELINE_STAGE_HEIGHT) {
                sd_animation_assets_close_clip(&reader);
                publish_error(request.generation, clip_index, 0, SIGN_ANIMATION_PIPELINE_ERROR_OPEN);
                continue;
            }

            bool failed = false;
            for (uint32_t logical_index = 0;
                 logical_index < (uint32_t)reader.manifest.frame_count * SIGN_ANIMATION_PIPELINE_PASSES;
                 ++logical_index) {
                const uint16_t frame_index = logical_index % reader.manifest.frame_count;
                uint8_t raw_slot = 0;
                bool acquired = false;
                while (generation_is_current(request.generation) && !acquired) {
                    acquired = xQueueReceive(s_raw_free_queue, &raw_slot, PIPELINE_RETRY_TICKS) == pdTRUE;
                }
                if (!generation_is_current(request.generation)) {
                    if (acquired) release_raw_slot(raw_slot);
                    break;
                }

                size_t bytes = 0;
                uint32_t read_ms = 0;
                if (!sd_animation_assets_read_clip_frame(&reader,
                                                          frame_index,
                                                          s_raw_buffers[raw_slot],
                                                          PIPELINE_RAW_BYTES,
                                                          &bytes,
                                                          &read_ms)) {
                    release_raw_slot(raw_slot);
                    publish_error(request.generation,
                                  clip_index,
                                  frame_index,
                                  SIGN_ANIMATION_PIPELINE_ERROR_READ);
                    failed = true;
                    break;
                }

                RawFrameMessage message = {
                    .generation = request.generation,
                    .clip_index = clip_index,
                    .frame_index = frame_index,
                    .logical_index = logical_index,
                    .slot = raw_slot,
                    .bytes = bytes,
                    .read_ms = read_ms,
                    .manifest = reader.manifest,
                };
                if (!queue_send_while_current(s_raw_ready_queue,
                                              &message,
                                              request.generation)) {
                    release_raw_slot(raw_slot);
                    break;
                }
            }
            const uint16_t queued_frame_count = reader.manifest.frame_count;
            sd_animation_assets_close_clip(&reader);
            if (failed) {
                ESP_LOGW(PIPELINE_TAG,
                         "Clip %s stopped after a storage error",
                         clip_name);
            } else if (generation_is_current(request.generation)) {
                ESP_LOGD(PIPELINE_TAG,
                         "Clip %s queued for decode (%u frames, open=%u ms)",
                         clip_name,
                         (unsigned)queued_frame_count,
                         (unsigned)open_ms);
            }
        }
    }
}

static void pipeline_decoder_task(void *arg)
{
    (void)arg;
    (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    uint32_t failed_generation = 0;
    int failed_clip = -1;
    for (;;) {
        RawFrameMessage raw = {};
        if (xQueueReceive(s_raw_ready_queue, &raw, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (raw.slot >= PIPELINE_RAW_SLOTS) {
            continue;
        }
        if (!generation_is_current(raw.generation) ||
            (raw.generation == failed_generation && raw.clip_index == failed_clip)) {
            release_raw_slot(raw.slot);
            continue;
        }

        uint8_t rgb_slot = 0;
        bool acquired = false;
        while (generation_is_current(raw.generation) && !acquired) {
            acquired = xQueueReceive(s_rgb_free_queue, &rgb_slot, PIPELINE_RETRY_TICKS) == pdTRUE;
        }
        if (!generation_is_current(raw.generation)) {
            if (acquired) release_rgb_slot(rgb_slot);
            release_raw_slot(raw.slot);
            continue;
        }

        uint32_t decode_ms = 0;
        const bool decoded = decode_frame(&raw,
                                          s_rgb_buffers[rgb_slot],
                                          &decode_ms);
        release_raw_slot(raw.slot);
        if (!decoded) {
            release_rgb_slot(rgb_slot);
            ESP_LOGE(PIPELINE_TAG,
                     "JPEG decode failed at frame %u",
                     (unsigned)raw.frame_index);
            publish_error(raw.generation,
                          raw.clip_index,
                          raw.frame_index,
                          SIGN_ANIMATION_PIPELINE_ERROR_DECODE);
            failed_generation = raw.generation;
            failed_clip = raw.clip_index;
            continue;
        }

        SignAnimationPipelineFrame frame = {
            .generation = raw.generation,
            .clip_index = raw.clip_index,
            .frame_index = raw.frame_index,
            .logical_index = raw.logical_index,
            .slot = rgb_slot,
            .read_ms = raw.read_ms,
            .decode_ms = decode_ms,
            .manifest = raw.manifest,
        };
        if (!queue_send_while_current(s_rgb_ready_queue,
                                      &frame,
                                      raw.generation)) {
            release_rgb_slot(rgb_slot);
        }
    }
}

static void free_allocations(void)
{
    /* Failed startup workers are still at the notification gate. */
    if (s_worker_task != NULL) vTaskDelete(s_worker_task);
    if (s_decoder_task != NULL) vTaskDelete(s_decoder_task);
    s_worker_task = NULL;
    s_decoder_task = NULL;
    QueueHandle_t *queues[] = {
        &s_request_queue, &s_raw_free_queue, &s_raw_ready_queue,
        &s_rgb_free_queue, &s_rgb_ready_queue, &s_error_queue,
    };
    for (size_t i = 0; i < sizeof(queues) / sizeof(queues[0]); ++i) {
        if (*queues[i] != NULL) vQueueDelete(*queues[i]);
        *queues[i] = NULL;
    }
    for (size_t i = 0; i < PIPELINE_RAW_SLOTS; ++i) {
        free(s_raw_buffers[i]);
        s_raw_buffers[i] = NULL;
    }
    for (size_t i = 0; i < SIGN_ANIMATION_PIPELINE_RGB_SLOTS; ++i) {
        free(s_rgb_buffers[i]);
        s_rgb_buffers[i] = NULL;
    }
}

bool sign_animation_pipeline_start(void)
{
    if (s_started) {
        return true;
    }

    s_request_queue = xQueueCreate(1, sizeof(PipelineRequest));
    s_raw_free_queue = xQueueCreate(PIPELINE_RAW_SLOTS, sizeof(uint8_t));
    s_raw_ready_queue = xQueueCreate(PIPELINE_RAW_SLOTS, sizeof(RawFrameMessage));
    s_rgb_free_queue = xQueueCreate(SIGN_ANIMATION_PIPELINE_RGB_SLOTS, sizeof(uint8_t));
    s_rgb_ready_queue = xQueueCreate(SIGN_ANIMATION_PIPELINE_RGB_SLOTS,
                                     sizeof(SignAnimationPipelineFrame));
    /* At most one reader and one decoder error per clip in a generation. */
    s_error_queue = xQueueCreate(2U * SIGN_ANIMATION_PIPELINE_MAX_CLIPS,
                                sizeof(SignAnimationPipelineError));
    if (s_request_queue == NULL || s_raw_free_queue == NULL ||
        s_raw_ready_queue == NULL || s_rgb_free_queue == NULL ||
        s_rgb_ready_queue == NULL || s_error_queue == NULL) {
        ESP_LOGE(PIPELINE_TAG, "Pipeline queue allocation failed");
        free_allocations();
        return false;
    }

    for (size_t i = 0; i < PIPELINE_RAW_SLOTS; ++i) {
        s_raw_buffers[i] = aligned_spiram_alloc(PIPELINE_RAW_BYTES);
    }
    for (size_t i = 0; i < SIGN_ANIMATION_PIPELINE_RGB_SLOTS; ++i) {
        s_rgb_buffers[i] = aligned_spiram_alloc(PIPELINE_RGB565_BYTES);
    }
    for (size_t i = 0; i < PIPELINE_RAW_SLOTS; ++i) {
        if (s_raw_buffers[i] == NULL) {
            ESP_LOGE(PIPELINE_TAG, "JPEG input buffer %u allocation failed", (unsigned)i);
        }
    }
    for (size_t i = 0; i < SIGN_ANIMATION_PIPELINE_RGB_SLOTS; ++i) {
        if (s_rgb_buffers[i] == NULL) {
            ESP_LOGE(PIPELINE_TAG, "RGB565 buffer %u allocation failed", (unsigned)i);
        }
    }
    bool allocations_ok = true;
    for (size_t i = 0; i < PIPELINE_RAW_SLOTS; ++i) {
        allocations_ok = allocations_ok && s_raw_buffers[i] != NULL;
    }
    for (size_t i = 0; i < SIGN_ANIMATION_PIPELINE_RGB_SLOTS; ++i) {
        allocations_ok = allocations_ok && s_rgb_buffers[i] != NULL;
    }
    if (!allocations_ok) {
        free_allocations();
        return false;
    }

    for (uint8_t i = 0; i < PIPELINE_RAW_SLOTS; ++i) {
        (void)xQueueSend(s_raw_free_queue, &i, 0);
    }
    for (uint8_t i = 0; i < SIGN_ANIMATION_PIPELINE_RGB_SLOTS; ++i) {
        (void)xQueueSend(s_rgb_free_queue, &i, 0);
    }

    atomic_store(&s_requested_generation, 0);
    const BaseType_t worker_created = xTaskCreatePinnedToCore(sign_anim_worker_task,
                                "sign_anim_worker",
                                8192,
                                NULL,
                                5,
                                &s_worker_task,
                                PIPELINE_CORE);
    const BaseType_t decoder_created = worker_created == pdPASS
        ? xTaskCreatePinnedToCore(pipeline_decoder_task,
                                "aura_jpeg_decode",
                                8192,
                                NULL,
                                4,
                                &s_decoder_task,
                                PIPELINE_CORE)
        : pdFAIL;
    if (worker_created != pdPASS || decoder_created != pdPASS) {
        ESP_LOGE(PIPELINE_TAG,
                 "Pipeline task creation failed: worker=%ld decoder=%ld internal_free=%u largest=%u",
                 (long)worker_created,
                 (long)decoder_created,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        free_allocations();
        return false;
    }
    s_started = true;
    xTaskNotifyGive(s_worker_task);
    xTaskNotifyGive(s_decoder_task);
    ESP_LOGI(PIPELINE_TAG,
             "Pipeline ready: raw=%u x %u B, rgb=%u x %u B, core=%d",
             (unsigned)PIPELINE_RAW_SLOTS,
             (unsigned)PIPELINE_RAW_BYTES,
             (unsigned)SIGN_ANIMATION_PIPELINE_RGB_SLOTS,
             (unsigned)PIPELINE_RGB565_BYTES,
             PIPELINE_CORE);
    return true;
}

bool sign_animation_pipeline_request(const char clip_names[][SD_JPEG_CLIP_NAME_MAX],
                                     size_t clip_count, size_t first_clip,
                                     uint32_t generation)
{
    if (!s_started || clip_names == NULL || clip_count > SIGN_ANIMATION_PIPELINE_MAX_CLIPS ||
        first_clip >= clip_count) {
        return false;
    }
    PipelineRequest request = {
        .generation = generation,
        .clip_count = clip_count,
        .first_clip = first_clip,
    };
    for (size_t i = first_clip; i < clip_count; ++i) {
        const size_t length = strnlen(clip_names[i], SD_JPEG_CLIP_NAME_MAX);
        if (length == 0 || length == SD_JPEG_CLIP_NAME_MAX) return false;
        memcpy(request.clip_names[i], clip_names[i], length + 1U);
    }
    atomic_store(&s_requested_generation, generation);
    return xQueueOverwrite(s_request_queue, &request) == pdTRUE;
}

void sign_animation_pipeline_cancel(uint32_t generation)
{
    if (!s_started) {
        return;
    }
    PipelineRequest request = {
        .generation = generation,
    };
    atomic_store(&s_requested_generation, generation);
    (void)xQueueOverwrite(s_request_queue, &request);
    if (s_error_queue != NULL) {
        SignAnimationPipelineError discarded = {};
        while (xQueueReceive(s_error_queue, &discarded, 0) == pdTRUE) {
        }
    }
}

bool sign_animation_pipeline_receive_frame(SignAnimationPipelineFrame *out_frame)
{
    return s_rgb_ready_queue != NULL && out_frame != NULL &&
           xQueueReceive(s_rgb_ready_queue, out_frame, 0) == pdTRUE;
}

bool sign_animation_pipeline_receive_error(SignAnimationPipelineError *out_error)
{
    return s_error_queue != NULL && out_error != NULL &&
           xQueueReceive(s_error_queue, out_error, 0) == pdTRUE;
}

void sign_animation_pipeline_release_frame(uint8_t slot)
{
    release_rgb_slot(slot);
}

void sign_animation_pipeline_discard_ready(void)
{
    if (s_rgb_ready_queue == NULL) {
        return;
    }
    SignAnimationPipelineFrame frame = {};
    while (xQueueReceive(s_rgb_ready_queue, &frame, 0) == pdTRUE) {
        release_rgb_slot(frame.slot);
    }
}

const uint8_t *sign_animation_pipeline_frame_buffer(uint8_t slot)
{
    return slot < SIGN_ANIMATION_PIPELINE_RGB_SLOTS ? s_rgb_buffers[slot] : NULL;
}
