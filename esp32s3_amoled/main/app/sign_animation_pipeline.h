#ifndef SIGN_ANIMATION_PIPELINE_H
#define SIGN_ANIMATION_PIPELINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "services_sd_animation_assets.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SIGN_ANIMATION_PIPELINE_RGB_SLOTS 3
#define SIGN_ANIMATION_PIPELINE_PASSES 1U
#define SIGN_ANIMATION_PIPELINE_MAX_CLIPS 24U

typedef struct {
    uint32_t generation;
    uint8_t clip_index;
    uint16_t frame_index;
    uint32_t logical_index; /* Monotonic across both passes; frame_index is on SD. */
    uint8_t slot;
    uint32_t read_ms;
    uint32_t decode_ms;
    SdJpegAnimationManifest manifest;
} SignAnimationPipelineFrame;

typedef enum {
    SIGN_ANIMATION_PIPELINE_ERROR_OPEN = 1,
    SIGN_ANIMATION_PIPELINE_ERROR_READ = 2,
    SIGN_ANIMATION_PIPELINE_ERROR_DECODE = 3,
} SignAnimationPipelineErrorCode;

typedef struct {
    uint32_t generation;
    uint8_t clip_index;
    uint16_t frame_index;
    SignAnimationPipelineErrorCode code;
} SignAnimationPipelineError;

/* Control/receive/release calls are serialized on the LVGL task. Startup is
 * retryable after failure. Workers stay gated until all resources commit.
 * Each request streams the sequence from first_clip, two passes per clip,
 * without a whole-clip decode cache. Clip indices refer to the supplied array.
 * Names are copied before return. Use a fresh generation when replacing a
 * sequence; natural clip transitions must not cancel or discard ready frames.
 * Errors are lossless and clip-indexed; consumers must drain and retain future
 * errors until reaching their target clip, then abandon that clip on error.
 * A received frame owns its slot until release; cancellation does not revoke
 * ownership. Consumers must reject stale generations and release their slots.
 */
bool sign_animation_pipeline_start(void);
bool sign_animation_pipeline_request(const char clip_names[][SD_JPEG_CLIP_NAME_MAX],
                                     size_t clip_count, size_t first_clip,
                                     uint32_t generation);
void sign_animation_pipeline_cancel(uint32_t generation);

bool sign_animation_pipeline_receive_frame(SignAnimationPipelineFrame *out_frame);
bool sign_animation_pipeline_receive_error(SignAnimationPipelineError *out_error);
void sign_animation_pipeline_release_frame(uint8_t slot);
void sign_animation_pipeline_discard_ready(void);
const uint8_t *sign_animation_pipeline_frame_buffer(uint8_t slot);

#ifdef __cplusplus
}
#endif

#endif
