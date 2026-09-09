#include "sign_animation_player.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"

#include "sign_animation_pipeline.h"
#include "services_sd_animation_assets.h"

#define SIGN_QUEUE_CAPACITY SIGN_ANIMATION_PIPELINE_MAX_CLIPS
#define SIGN_TIMER_PERIOD_MS 5
#define SIGN_STAGE_WIDTH 320
#define SIGN_STAGE_HEIGHT 220
#define SIGN_JPEG_RGB565_BYTES (SIGN_STAGE_WIDTH * SIGN_STAGE_HEIGHT * 2U)
#define SIGN_INVALID_SLOT 0xFFU
#define SIGN_FINAL_POSE_HOLD_US 700000ULL

typedef struct {
    /* SignQueueEntry holds verified SignAvatars SMPL-X 3D JPEG assets only. */
    char jpeg_name[SD_JPEG_CLIP_NAME_MAX];
    char display_word[SD_JPEG_WORD_MAX];
} SignQueueEntry;

#define ARRAY_SIZE(values) (sizeof(values) / sizeof((values)[0]))

static const char *TAG = "SIGN_ANIM";




typedef struct {
    const char *token;
    const char *clip;
} SdJpegAlias;

/* FAT 8.3 aliases for the verified SignAvatars/WLASL research pack. */
static const SdJpegAlias JPEG_ALIASES[] = {
    {"about", "ABOUT"},
    {"after", "AFTER"},
    {"again", "AGAIN"},
    {"agree", "AGREE"},
    {"airplane", "AIRPLANE"},
    {"all", "ALL"},
    {"allow", "ALLOW"},
    {"almost", "ALMOST"},
    {"alone", "ALONE"},
    {"already", "ALREADY"},
    {"always", "ALWAYS"},
    {"amazing", "AMAZING"},
    {"angry", "ANGRY"},
    {"animal", "ANIMAL"},
    {"another", "ANOTHER"},
    {"answer", "ANSWER"},
    {"apartment", "APT"},
    {"apple", "APPLE"},
    {"appointment", "APPT"},
    {"arrive", "ARRIVE"},
#include "generated_daily_animation_aliases.inc"
};

static lv_obj_t *s_overlay = NULL;
static lv_obj_t *s_word_label = NULL;
static lv_obj_t *s_sequence_label = NULL;
static lv_obj_t *s_progress_bar = NULL;
static lv_obj_t *s_primary_label = NULL;
static lv_obj_t *s_jpeg_image = NULL;
static lv_timer_t *s_timer = NULL;

static SignQueueEntry s_queue[SIGN_QUEUE_CAPACITY];
static SdJpegAnimationManifest s_jpeg_manifest = {};
static lv_img_dsc_t s_jpeg_descriptors[SIGN_ANIMATION_PIPELINE_RGB_SLOTS] = {};
static bool s_jpeg_mode = false;
static size_t s_jpeg_frame_index = 0;
static uint32_t s_jpeg_total_read_ms = 0;
static uint32_t s_jpeg_total_decode_ms = 0;
static uint32_t s_jpeg_max_read_ms = 0;
static uint32_t s_jpeg_max_decode_ms = 0;
static uint32_t s_jpeg_frames_decoded = 0;
static uint32_t s_jpeg_present_intervals = 0;
static uint64_t s_jpeg_present_interval_us = 0;
static uint32_t s_jpeg_max_present_interval_ms = 0;
static uint64_t s_last_present_us = 0;
static uint32_t s_jpeg_rebuffer_count = 0;
static bool s_jpeg_rebuffer_logged = false;
static size_t s_queue_count = 0;
static size_t s_queue_index = 0;
static uint64_t s_next_frame_deadline_us = 0;
static uint8_t s_current_slot = SIGN_INVALID_SLOT;
static SignAnimationPipelineFrame s_pending_frames[SIGN_ANIMATION_PIPELINE_RGB_SLOTS];
static size_t s_pending_count = 0;
static bool s_frame_rendered = false;
static bool s_frame_draw_pending = false;
static bool s_waiting_for_first_frame = false;
static uint64_t s_clip_epoch_us = 0;
static uint32_t s_playback_generation = 0;
static SignAnimationPipelineError s_clip_errors[SIGN_QUEUE_CAPACITY];
static size_t s_rendered_clip_count = 0;
static size_t s_failed_clip_count = 0;
static bool s_playing = false;
static SignAnimationFinishedCallback s_finished_callback = NULL;
static void *s_finished_user_data = NULL;

static lv_color_t color_hex(uint32_t hex)
{
    return lv_color_hex(hex);
}


static const char *jpeg_clip_for_token(const char *token)
{
    if (token == NULL) {
        return NULL;
    }
    for (size_t i = 0; i < ARRAY_SIZE(JPEG_ALIASES); ++i) {
        if (strcmp(token, JPEG_ALIASES[i].token) == 0) {
            return JPEG_ALIASES[i].clip;
        }
    }
    return NULL;
}

static bool ensure_pipeline(void)
{
    if (!sign_animation_pipeline_start()) {
        return false;
    }
    for (uint8_t slot = 0;
         slot < SIGN_ANIMATION_PIPELINE_RGB_SLOTS;
         ++slot) {
        memset(&s_jpeg_descriptors[slot], 0, sizeof(s_jpeg_descriptors[slot]));
        s_jpeg_descriptors[slot].header.always_zero = 0;
        s_jpeg_descriptors[slot].header.w = SIGN_STAGE_WIDTH;
        s_jpeg_descriptors[slot].header.h = SIGN_STAGE_HEIGHT;
        s_jpeg_descriptors[slot].header.cf = LV_IMG_CF_TRUE_COLOR;
        s_jpeg_descriptors[slot].data_size = SIGN_JPEG_RGB565_BYTES;
        s_jpeg_descriptors[slot].data = sign_animation_pipeline_frame_buffer(slot);
    }
    return true;
}

static void set_jpeg_visible(bool visible)
{
    if (!visible) {
        s_jpeg_mode = false;
    }
    if (s_jpeg_image == NULL) {
        return;
    }
    if (visible) {
        lv_obj_clear_flag(s_jpeg_image, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_jpeg_image);
    } else {
        lv_obj_add_flag(s_jpeg_image, LV_OBJ_FLAG_HIDDEN);
    }
}

static uint64_t frame_pts_us(const SdJpegAnimationManifest *manifest,
                             uint32_t logical_index)
{
    if (manifest == NULL || manifest->fps_num == 0 || manifest->fps_den == 0) {
        return (uint64_t)logical_index *
            (uint64_t)(manifest != NULL && manifest->frame_ms > 0
                           ? manifest->frame_ms
                           : 100) * 1000ULL;
    }
    return ((uint64_t)logical_index * 1000000ULL * manifest->fps_den) /
           manifest->fps_num;
}

static void release_current_frame(void)
{
    static const lv_color_t blank_pixel = {0};
    static const lv_img_dsc_t blank_image = {
        .header = {.cf = LV_IMG_CF_TRUE_COLOR, .w = 1, .h = 1},
        .data_size = sizeof(blank_pixel),
        .data = (const uint8_t *)&blank_pixel,
    };
    if (s_current_slot != SIGN_INVALID_SLOT) {
        /* Detach before the worker can overwrite the source storage. */
        if (s_jpeg_image != NULL) {
            lv_obj_add_flag(s_jpeg_image, LV_OBJ_FLAG_HIDDEN);
            lv_img_set_src(s_jpeg_image, &blank_image);
        }
        lv_img_cache_invalidate_src(&s_jpeg_descriptors[s_current_slot]);
        sign_animation_pipeline_release_frame(s_current_slot);
        s_current_slot = SIGN_INVALID_SLOT;
    }
    s_frame_rendered = false;
    s_frame_draw_pending = false;
}

static void release_pending_frame(void)
{
    for (size_t i = 0; i < s_pending_count; ++i) {
        sign_animation_pipeline_release_frame(s_pending_frames[i].slot);
    }
    s_pending_count = 0;
}

static void cancel_clip_pipeline(void)
{
    ++s_playback_generation;
    sign_animation_pipeline_cancel(s_playback_generation);
    release_current_frame();
    release_pending_frame();
    sign_animation_pipeline_discard_ready();
    memset(s_clip_errors, 0, sizeof(s_clip_errors));
    s_waiting_for_first_frame = false;
}

static void cancel_pipeline_keep_current_frame(void)
{
    ++s_playback_generation;
    sign_animation_pipeline_cancel(s_playback_generation);
    release_pending_frame();
    sign_animation_pipeline_discard_ready();
    s_waiting_for_first_frame = false;
}

static void abort_playback_without_callback(void)
{
    cancel_clip_pipeline();
    s_playing = false;
    if (s_timer != NULL) {
        lv_timer_del(s_timer);
        s_timer = NULL;
    }
    if (s_overlay != NULL) {
        set_jpeg_visible(false);
        lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    }
}

static void mark_current_clip_failed(void)
{
    if (s_queue_index < s_queue_count) {
        ++s_failed_clip_count;
    }
}

static void set_frame_source(const SignAnimationPipelineFrame *frame)
{
    if (frame == NULL || frame->slot >= SIGN_ANIMATION_PIPELINE_RGB_SLOTS ||
        s_jpeg_image == NULL) {
        return;
    }
    const uint8_t old_slot = s_current_slot;
    s_jpeg_descriptors[frame->slot].data =
        sign_animation_pipeline_frame_buffer(frame->slot);
    lv_img_cache_invalidate_src(&s_jpeg_descriptors[frame->slot]);
    lv_img_set_src(s_jpeg_image, &s_jpeg_descriptors[frame->slot]);
    lv_obj_invalidate(s_jpeg_image);
    s_current_slot = frame->slot;
    s_frame_rendered = false;
    s_frame_draw_pending = false;
    set_jpeg_visible(true);
    if (old_slot != SIGN_INVALID_SLOT && old_slot != frame->slot) {
        lv_img_cache_invalidate_src(&s_jpeg_descriptors[old_slot]);
        sign_animation_pipeline_release_frame(old_slot);
    }
}

static void frame_drawn_cb(lv_event_t *event)
{
    (void)event;
    if (s_current_slot != SIGN_INVALID_SLOT && !s_frame_rendered) {
        s_frame_draw_pending = true;
    }
}

void sign_animation_player_refresh_complete(void)
{
    /* DRAW_POST occurs once per partial-render strip. Arm the hold only after
     * LVGL's complete refresh, not after the first strip of the image. */
    if (s_frame_draw_pending && s_current_slot != SIGN_INVALID_SLOT &&
        s_jpeg_manifest.frame_count != 0) {
        s_frame_draw_pending = false;
        s_frame_rendered = true;
        const uint64_t now_us = (uint64_t)esp_timer_get_time();
        if (s_last_present_us != 0 && now_us > s_last_present_us) {
            const uint64_t interval_us = now_us - s_last_present_us;
            ++s_jpeg_present_intervals;
            s_jpeg_present_interval_us += interval_us;
            const uint64_t interval_ms = interval_us / 1000ULL;
            if (interval_ms > s_jpeg_max_present_interval_ms) {
                s_jpeg_max_present_interval_ms =
                    interval_ms > UINT32_MAX ? UINT32_MAX : (uint32_t)interval_ms;
            }
        }
        s_last_present_us = now_us;
        if (s_clip_epoch_us == 0) {
            s_clip_epoch_us = now_us;
        }
        const uint32_t total_frames =
            (uint32_t)s_jpeg_manifest.frame_count * SIGN_ANIMATION_PIPELINE_PASSES;
        const uint32_t next_logical_index = (uint32_t)s_jpeg_frame_index + 1U;
        if (next_logical_index >= total_frames &&
            s_queue_index + 1U >= s_queue_count) {
            /* The final-pose hold starts when the final refresh completes. */
            s_next_frame_deadline_us = now_us + SIGN_FINAL_POSE_HOLD_US;
        } else {
            s_next_frame_deadline_us = s_clip_epoch_us +
                frame_pts_us(&s_jpeg_manifest, next_logical_index);
        }
    }
}

static void queue_text_token(const char *token, SignQueueEntry *queue, size_t *count)
{
    if (*count >= SIGN_QUEUE_CAPACITY) {
        return;
    }

    const char *jpeg_clip = jpeg_clip_for_token(token);
    if (jpeg_clip == NULL) {
        return;
    }

    SignQueueEntry *entry = &queue[(*count)++];
    memset(entry, 0, sizeof(*entry));
    for (size_t i = 0; token[i] != '\0' &&
                       i < sizeof(entry->display_word) - 1; ++i) {
        entry->display_word[i] = token[i] == '_'
                                     ? ' '
                                     : (char)toupper((unsigned char)token[i]);
    }
    strlcpy(entry->jpeg_name, jpeg_clip, sizeof(entry->jpeg_name));
    for (size_t i = 0; entry->jpeg_name[i] != '\0'; ++i) {
        entry->jpeg_name[i] = (char)toupper((unsigned char)entry->jpeg_name[i]);
    }
}

static size_t map_text_to_queue(const char *text, SignQueueEntry *queue)
{
    size_t count = 0;
    if (text == NULL) {
        return 0;
    }

    char token[SD_ANIMATION_NAME_MAX] = {};
    size_t token_length = 0;
    bool token_too_long = false;
    for (const unsigned char *cursor = (const unsigned char *)text;; ++cursor) {
        const int value = *cursor;
        if (isalnum(value) || value == '_') {
            if (token_length < sizeof(token) - 1) {
                token[token_length++] = (char)tolower(value);
            } else {
                token_too_long = true;
            }
        } else if (token_length > 0) {
            token[token_length] = '\0';
            if (!token_too_long) {
                queue_text_token(token, queue, &count);
            }
            token_length = 0;
            token_too_long = false;
            token[0] = '\0';
        }
        if (value == '\0' || count == SIGN_QUEUE_CAPACITY) {
            break;
        }
    }
    return count;
}

static void update_sequence_label(void)
{
    if (s_sequence_label == NULL) {
        return;
    }
    char sequence[96] = {};
    for (size_t i = 0; i < s_queue_count; ++i) {
        const SignQueueEntry *entry = &s_queue[i];
        const char *word = entry->display_word[0] != '\0'
                               ? entry->display_word
                               : entry->jpeg_name;
        if (i > 0) {
            strlcat(sequence, "  ", sizeof(sequence));
        }
        strlcat(sequence, word, sizeof(sequence));
    }
    lv_label_set_text(s_sequence_label, sequence);
}

static void leave_jpeg_mode(void)
{
    if (s_jpeg_mode && s_jpeg_frames_decoded > 0) {
        ESP_LOGI(TAG,
                 "JPEG clip %s ended: %u frames, avg read=%u ms, max read=%u ms, "
                 "avg decode=%u ms, max decode=%u ms, present avg=%u ms, present max=%u ms",
                 s_jpeg_manifest.word,
                 (unsigned)s_jpeg_frames_decoded,
                 (unsigned)(s_jpeg_total_read_ms / s_jpeg_frames_decoded),
                 (unsigned)s_jpeg_max_read_ms,
                 (unsigned)(s_jpeg_total_decode_ms / s_jpeg_frames_decoded),
                 (unsigned)s_jpeg_max_decode_ms,
                 (unsigned)(s_jpeg_present_intervals == 0
                                ? 0
                                : s_jpeg_present_interval_us /
                                      s_jpeg_present_intervals / 1000ULL),
                 (unsigned)s_jpeg_max_present_interval_ms);
        if (s_jpeg_rebuffer_count > 0) {
            ESP_LOGW(TAG, "JPEG clip %s rebuffered %u time(s)",
                     s_jpeg_manifest.word,
                     (unsigned)s_jpeg_rebuffer_count);
        }
    }
    s_jpeg_mode = false;
}

static void finish_playback(void)
{
    /* Stop production and release queued buffers, but retain the displayed
     * slot so the last gesture remains visible until Close or Replay. */
    cancel_pipeline_keep_current_frame();
    s_playing = false;
    if (s_timer != NULL) {
        lv_timer_del(s_timer);
        s_timer = NULL;
    }
    leave_jpeg_mode();
    lv_label_set_text(s_word_label, "Finished");
    lv_label_set_text(s_primary_label, "Replay");
    lv_bar_set_value(s_progress_bar, 100, LV_ANIM_ON);
    ESP_LOGI(TAG,
             "Animation sequence complete (%u signs, rendered=%u, failed=%u)",
             (unsigned)s_queue_count,
             (unsigned)s_rendered_clip_count,
             (unsigned)s_failed_clip_count);
    if (s_finished_callback != NULL) {
        const SignAnimationPlaybackResult result =
            s_rendered_clip_count == 0
                ? SIGN_ANIMATION_PLAYBACK_NO_PLAYABLE_ASSETS
                : s_failed_clip_count > 0
                      ? SIGN_ANIMATION_PLAYBACK_COMPLETED_WITH_SKIPS
                      : SIGN_ANIMATION_PLAYBACK_COMPLETED;
        s_finished_callback(result, s_finished_user_data);
    }
}

static bool begin_current_animation(bool restart_pipeline)
{
    leave_jpeg_mode();
    if (s_queue_index >= s_queue_count) {
        finish_playback();
        return true;
    }
    if (restart_pipeline) {
        cancel_clip_pipeline();
        char names[SIGN_QUEUE_CAPACITY][SD_JPEG_CLIP_NAME_MAX] = {};
        for (size_t i = 0; i < s_queue_count; ++i) {
            strlcpy(names[i], s_queue[i].jpeg_name, sizeof(names[i]));
        }
        if (!ensure_pipeline() ||
            !sign_animation_pipeline_request(names, s_queue_count, s_queue_index,
                                             s_playback_generation)) {
            ESP_LOGE(TAG, "Asynchronous JPEG sequence is unavailable");
            abort_playback_without_callback();
            return false;
        }
    }
    /* Natural transitions retain the displayed slot and all future frames. */
    memset(&s_jpeg_manifest, 0, sizeof(s_jpeg_manifest));
    s_jpeg_total_read_ms = 0;
    s_jpeg_total_decode_ms = 0;
    s_jpeg_max_read_ms = 0;
    s_jpeg_max_decode_ms = 0;
    s_jpeg_frames_decoded = 0;
    s_jpeg_present_intervals = 0;
    s_jpeg_present_interval_us = 0;
    s_jpeg_max_present_interval_ms = 0;
    s_last_present_us = 0;
    s_jpeg_rebuffer_count = 0;
    s_jpeg_rebuffer_logged = false;
    s_waiting_for_first_frame = true;
    s_clip_epoch_us = 0;
    s_next_frame_deadline_us = 0;
    s_jpeg_frame_index = 0;
    const SignQueueEntry *entry = &s_queue[s_queue_index];
    lv_label_set_text_fmt(s_word_label, "%s  ASL   %u/%u",
                          entry->display_word[0] ? entry->display_word : entry->jpeg_name,
                          (unsigned)(s_queue_index + 1), (unsigned)s_queue_count);
    lv_label_set_text(s_primary_label, "Skip");
    return true;
}

static void animation_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (!s_playing || s_queue_index >= s_queue_count) {
        finish_playback();
        return;
    }

    SignAnimationPipelineError error = {};
    while (sign_animation_pipeline_receive_error(&error)) {
        if (error.generation != s_playback_generation || error.clip_index >= s_queue_count) {
            continue;
        }
        s_clip_errors[error.clip_index] = error;
    }

    /* Future errors cannot cut short the current clip or its final display. */
    if (s_current_slot != SIGN_INVALID_SLOT &&
        (!s_frame_rendered || (uint64_t)esp_timer_get_time() < s_next_frame_deadline_us)) {
        return;
    }
    if (s_clip_errors[s_queue_index].code != 0) {
        error = s_clip_errors[s_queue_index];
        ESP_LOGE(TAG,
                 "JPEG clip %s failed at frame %u (error=%d); advancing",
                 s_queue_index < s_queue_count ? s_queue[s_queue_index].jpeg_name : "?",
                 (unsigned)error.frame_index,
                 (int)error.code);
        mark_current_clip_failed();
        ++s_queue_index;
        begin_current_animation(false);
        return;
    }

    size_t kept = 0;
    for (size_t i = 0; i < s_pending_count; ++i) {
        if (s_pending_frames[i].clip_index < s_queue_index) {
            sign_animation_pipeline_release_frame(s_pending_frames[i].slot);
        } else {
            s_pending_frames[kept++] = s_pending_frames[i];
        }
    }
    s_pending_count = kept;
    SignAnimationPipelineFrame incoming = {};
    if (s_pending_count < SIGN_ANIMATION_PIPELINE_RGB_SLOTS) {
        while (sign_animation_pipeline_receive_frame(&incoming)) {
            if (incoming.generation != s_playback_generation ||
                incoming.clip_index < s_queue_index || incoming.clip_index >= s_queue_count ||
                incoming.slot >= SIGN_ANIMATION_PIPELINE_RGB_SLOTS) {
                sign_animation_pipeline_release_frame(incoming.slot);
                continue;
            }
            s_pending_frames[s_pending_count++] = incoming;
            if (s_pending_count == SIGN_ANIMATION_PIPELINE_RGB_SLOTS) break;
        }
    }

    if (s_waiting_for_first_frame) {
        if (s_pending_count == 0 || s_pending_frames[0].clip_index != s_queue_index) {
            return;
        }
        s_jpeg_manifest = s_pending_frames[0].manifest;
        if (s_jpeg_manifest.width != SIGN_STAGE_WIDTH ||
            s_jpeg_manifest.height != SIGN_STAGE_HEIGHT ||
            s_jpeg_manifest.frame_count == 0 ||
            s_pending_frames[0].logical_index != 0) {
            ESP_LOGE(TAG, "Invalid asynchronous JPEG manifest for %s",
                     s_queue[s_queue_index].jpeg_name);
            mark_current_clip_failed();
            ++s_queue_index;
            begin_current_animation(false);
            return;
        }
    }

    if (s_jpeg_manifest.frame_count == 0 ||
        s_queue_index >= s_queue_count) {
        return;
    }

    const uint32_t total_frames =
        (uint32_t)s_jpeg_manifest.frame_count * SIGN_ANIMATION_PIPELINE_PASSES;
    if (!s_waiting_for_first_frame) {
        if (s_jpeg_frame_index + 1 >= total_frames) {
            ++s_queue_index;
            begin_current_animation(false);
            return;
        }
    }

    if (!s_waiting_for_first_frame && s_pending_count == 0 &&
        !s_jpeg_rebuffer_logged) {
        ++s_jpeg_rebuffer_count;
        s_jpeg_rebuffer_logged = true;
    }
    const uint32_t next_index = s_waiting_for_first_frame ? 0 : s_jpeg_frame_index + 1U;
    const uint32_t remaining = total_frames - next_index;
    /* Initial prefill owns all three slots; rebuffer keeps the displayed slot. */
    uint32_t watermark = s_waiting_for_first_frame ?
        SIGN_ANIMATION_PIPELINE_RGB_SLOTS - (s_current_slot != SIGN_INVALID_SLOT ? 1U : 0U) :
        (s_jpeg_rebuffer_logged ? SIGN_ANIMATION_PIPELINE_RGB_SLOTS - 1U : 1U);
    if (watermark > remaining) watermark = remaining;
    if (s_pending_count < watermark) return;

    const SignAnimationPipelineFrame frame = s_pending_frames[0];
    if (frame.clip_index != s_queue_index || frame.logical_index != next_index) {
        ESP_LOGE(TAG, "Out-of-order JPEG frame; advancing");
        mark_current_clip_failed();
        ++s_queue_index;
        begin_current_animation(false);
        return;
    }
    s_jpeg_frame_index = next_index;
    if (s_waiting_for_first_frame) {
        ++s_rendered_clip_count;
    }
    set_frame_source(&frame);
    if (next_index == 0) {
        ESP_LOGI(TAG, "JPEG first frame %s: read=%u ms, decode=%u ms, %u/%u FPS",
                 s_queue[s_queue_index].jpeg_name, (unsigned)frame.read_ms,
                 (unsigned)frame.decode_ms, (unsigned)s_jpeg_manifest.fps_num,
                 (unsigned)s_jpeg_manifest.fps_den);
    }
    if (frame.frame_index == 0) {
        ESP_LOGI(TAG,
                 "JPEG clip %s pass %u/%u",
                 s_queue[s_queue_index].jpeg_name,
                 (unsigned)(next_index / s_jpeg_manifest.frame_count + 1U),
                 (unsigned)SIGN_ANIMATION_PIPELINE_PASSES);
    }
    s_jpeg_total_read_ms += frame.read_ms;
    s_jpeg_total_decode_ms += frame.decode_ms;
    if (frame.read_ms > s_jpeg_max_read_ms) s_jpeg_max_read_ms = frame.read_ms;
    if (frame.decode_ms > s_jpeg_max_decode_ms) s_jpeg_max_decode_ms = frame.decode_ms;
    ++s_jpeg_frames_decoded;
    --s_pending_count;
    memmove(s_pending_frames, s_pending_frames + 1,
            s_pending_count * sizeof(s_pending_frames[0]));
    s_waiting_for_first_frame = false;
    s_jpeg_mode = true;
    s_jpeg_rebuffer_logged = false;
    const uint32_t frame_progress = ((s_jpeg_frame_index + 1U) * 100U) / total_frames;
    const uint32_t total_progress =
        ((uint32_t)s_queue_index * 100U + frame_progress) / s_queue_count;
    lv_bar_set_value(s_progress_bar, (int32_t)total_progress, LV_ANIM_OFF);
}

static SignAnimationPlayResult start_queue(void)
{
    if (s_queue_count == 0 || s_overlay == NULL) {
        return s_overlay == NULL
                   ? SIGN_ANIMATION_PLAY_PLAYER_UNAVAILABLE
                   : SIGN_ANIMATION_PLAY_NO_MATCH;
    }
    if (s_timer != NULL) {
        lv_timer_del(s_timer);
        s_timer = NULL;
    }
    leave_jpeg_mode();
    s_queue_index = 0;
    s_playing = true;
    s_rendered_clip_count = 0;
    s_failed_clip_count = 0;
    update_sequence_label();
    lv_bar_set_value(s_progress_bar, 0, LV_ANIM_OFF);
    lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_overlay);
    if (!begin_current_animation(true)) {
        return SIGN_ANIMATION_PLAY_PIPELINE_UNAVAILABLE;
    }
    if (s_playing) {
        s_timer = lv_timer_create(animation_timer_cb, SIGN_TIMER_PERIOD_MS, NULL);
        if (s_timer == NULL) {
            abort_playback_without_callback();
            return SIGN_ANIMATION_PLAY_PLAYER_UNAVAILABLE;
        }
        ESP_LOGI(TAG, "Playing %u mapped signs", (unsigned)s_queue_count);
    }
    return SIGN_ANIMATION_PLAY_STARTED;
}

static SignAnimationPlayResult play_explicit_clip_name(const char *asset_name)
{
    if (s_overlay == NULL || asset_name == NULL) {
        return SIGN_ANIMATION_PLAY_PLAYER_UNAVAILABLE;
    }

    const size_t length = strnlen(asset_name, SD_JPEG_CLIP_NAME_MAX);
    if (length == 0 || length >= SD_JPEG_CLIP_NAME_MAX) {
        return SIGN_ANIMATION_PLAY_NO_MATCH;
    }

    SignQueueEntry candidate = {};
    for (size_t i = 0; i < length; ++i) {
        const unsigned char value = (unsigned char)asset_name[i];
        if (!isalnum(value)) {
            return SIGN_ANIMATION_PLAY_NO_MATCH;
        }
        candidate.jpeg_name[i] = (char)toupper(value);
        candidate.display_word[i] = candidate.jpeg_name[i];
    }

    if (!ensure_pipeline()) {
        return SIGN_ANIMATION_PLAY_PIPELINE_UNAVAILABLE;
    }
    s_queue[0] = candidate;
    s_queue_count = 1;
    return start_queue();
}

static void primary_button_cb(lv_event_t *event)
{
    (void)event;
    if (s_playing) {
        const size_t skipped = s_queue_index;
        do {
            ++s_queue_index;
        } while (s_queue_index < s_queue_count &&
                 strcmp(s_queue[skipped].jpeg_name, s_queue[s_queue_index].jpeg_name) == 0);
        (void)begin_current_animation(true);
    } else {
        (void)start_queue();
    }
}

static void close_button_cb(lv_event_t *event)
{
    (void)event;
    sign_animation_player_stop();
}

static lv_obj_t *create_button(lv_obj_t *parent,
                               const char *text,
                               lv_event_cb_t callback,
                               lv_obj_t **out_label)
{
    lv_obj_t *button = lv_btn_create(parent);
    lv_obj_set_size(button, 116, 34);
    lv_obj_set_style_radius(button, 10, LV_PART_MAIN);
    lv_obj_set_style_bg_color(button, color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(button, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_center(label);
    if (out_label != NULL) {
        *out_label = label;
    }
    return button;
}

bool sign_animation_player_create(lv_obj_t *parent,
                                  int16_t x,
                                  int16_t y,
                                  int16_t width,
                                  int16_t height)
{
    if (parent == NULL || width < SIGN_STAGE_WIDTH + 16 || height < 300) {
        return false;
    }

    s_overlay = lv_obj_create(parent);
    lv_obj_set_pos(s_overlay, x, y);
    lv_obj_set_size(s_overlay, width, height);
    lv_obj_set_style_bg_color(s_overlay, color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_overlay, color_hex(0x58a6ff), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_overlay, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(s_overlay, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_overlay, 0, LV_PART_MAIN);
    lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *caption = lv_label_create(s_overlay);
    lv_label_set_text(caption, "Prototype sign interpreter");
    lv_obj_set_style_text_color(caption, color_hex(0x8b949e), LV_PART_MAIN);
    lv_obj_set_style_text_font(caption, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_align(caption, LV_ALIGN_TOP_LEFT, 12, 8);

    s_word_label = lv_label_create(s_overlay);
    lv_label_set_text(s_word_label, "Ready");
    lv_obj_set_style_text_color(s_word_label, color_hex(0xf0f6fc), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_word_label, &lv_font_montserrat_18, LV_PART_MAIN);
    lv_obj_align(s_word_label, LV_ALIGN_TOP_RIGHT, -12, 5);

    lv_obj_t *stage = lv_obj_create(s_overlay);
    lv_obj_set_size(stage, SIGN_STAGE_WIDTH, SIGN_STAGE_HEIGHT);
    lv_obj_align(stage, LV_ALIGN_TOP_MID, 0, 34);
    lv_obj_set_style_bg_color(stage, color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(stage, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(stage, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(stage, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(stage, 0, LV_PART_MAIN);
    lv_obj_clear_flag(stage, LV_OBJ_FLAG_SCROLLABLE);

    s_jpeg_image = lv_img_create(stage);
    lv_obj_add_event_cb(s_jpeg_image, frame_drawn_cb, LV_EVENT_DRAW_POST, NULL);
    lv_obj_set_pos(s_jpeg_image, 0, 0);
    lv_obj_set_size(s_jpeg_image, SIGN_STAGE_WIDTH, SIGN_STAGE_HEIGHT);
    lv_obj_add_flag(s_jpeg_image, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_jpeg_image, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *placeholder = lv_label_create(stage);
    lv_label_set_text(placeholder, "SignAvatars 3D");
    lv_obj_set_style_text_color(placeholder, color_hex(0x484f58), LV_PART_MAIN);
    lv_obj_set_style_text_font(placeholder, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_center(placeholder);


    s_sequence_label = lv_label_create(s_overlay);
    lv_obj_set_width(s_sequence_label, width - 24);
    lv_label_set_long_mode(s_sequence_label, LV_LABEL_LONG_DOT);
    lv_label_set_text(s_sequence_label, "SignAvatars ASL & Daily Expressions");
    lv_obj_set_style_text_color(s_sequence_label, color_hex(0x8b949e), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_sequence_label, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_style_text_align(s_sequence_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(s_sequence_label, LV_ALIGN_TOP_MID, 0, 258);

    s_progress_bar = lv_bar_create(s_overlay);
    lv_obj_set_size(s_progress_bar, width - 24, 4);
    lv_obj_align(s_progress_bar, LV_ALIGN_TOP_MID, 0, 278);
    lv_bar_set_range(s_progress_bar, 0, 100);
    lv_bar_set_value(s_progress_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_progress_bar, color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_progress_bar, color_hex(0x58a6ff), LV_PART_INDICATOR);

    lv_obj_t *primary = create_button(s_overlay, "Skip", primary_button_cb, &s_primary_label);
    lv_obj_align(primary, LV_ALIGN_BOTTOM_LEFT, 42, -6);
    lv_obj_t *close = create_button(s_overlay, "Close", close_button_cb, NULL);
    lv_obj_align(close, LV_ALIGN_BOTTOM_RIGHT, -42, -6);

    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    return true;
}

bool sign_animation_player_prepare_pipeline(void)
{
    return ensure_pipeline();
}

SignAnimationPlayResult sign_animation_player_play_text(const char *text)
{
    if (s_overlay == NULL || text == NULL) {
        ESP_LOGE(TAG, "Animation player is not available");
        return SIGN_ANIMATION_PLAY_PLAYER_UNAVAILABLE;
    }
    SignQueueEntry candidate[SIGN_QUEUE_CAPACITY] = {};
    const size_t mapped = map_text_to_queue(text, candidate);
    if (mapped > 0) {
        if (!ensure_pipeline()) {
            ESP_LOGE(TAG, "JPEG animation pipeline is unavailable");
            return SIGN_ANIMATION_PLAY_PIPELINE_UNAVAILABLE;
        }
        memcpy(s_queue, candidate, mapped * sizeof(candidate[0]));
        s_queue_count = mapped;
        return start_queue();
    } else {
        ESP_LOGI(TAG, "No supported sign words in assistant text");
        return SIGN_ANIMATION_PLAY_NO_MATCH;
    }
}

bool sign_animation_player_play_sd_asset(const char *asset_name)
{
    return play_explicit_clip_name(asset_name) == SIGN_ANIMATION_PLAY_STARTED;
}

bool sign_animation_player_play_sd_skeletal_asset(const char *asset_name)
{
    return play_explicit_clip_name(asset_name) == SIGN_ANIMATION_PLAY_STARTED;
}

void sign_animation_player_stop(void)
{
    cancel_clip_pipeline();
    s_playing = false;
    if (s_timer != NULL) {
        lv_timer_del(s_timer);
        s_timer = NULL;
    }
    if (s_overlay != NULL) {
        leave_jpeg_mode();
        set_jpeg_visible(false);
        lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    }
}

bool sign_animation_player_is_playing(void)
{
    return s_playing;
}

void sign_animation_player_set_finished_callback(SignAnimationFinishedCallback callback,
                                                   void *user_data)
{
    s_finished_callback = callback;
    s_finished_user_data = user_data;
}

size_t sign_animation_player_supported_word_count(void)
{
    return ARRAY_SIZE(JPEG_ALIASES);
}

const char *sign_animation_player_supported_word(size_t index)
{
    return index < ARRAY_SIZE(JPEG_ALIASES) ? JPEG_ALIASES[index].token : NULL;
}
