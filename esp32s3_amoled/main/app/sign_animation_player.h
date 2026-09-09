#ifndef SIGN_ANIMATION_PLAYER_H
#define SIGN_ANIMATION_PLAYER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SIGN_ANIMATION_PLAY_STARTED = 0,
    SIGN_ANIMATION_PLAY_NO_MATCH,
    SIGN_ANIMATION_PLAY_PLAYER_UNAVAILABLE,
    SIGN_ANIMATION_PLAY_PIPELINE_UNAVAILABLE,
} SignAnimationPlayResult;

typedef enum {
    SIGN_ANIMATION_PLAYBACK_COMPLETED = 0,
    SIGN_ANIMATION_PLAYBACK_COMPLETED_WITH_SKIPS,
    SIGN_ANIMATION_PLAYBACK_NO_PLAYABLE_ASSETS,
} SignAnimationPlaybackResult;

typedef void (*SignAnimationFinishedCallback)(SignAnimationPlaybackResult result,
                                              void *user_data);

/*
 * Pre-rendered SD clip player. Public calls stay on the LVGL/LCD task; SD
 * reads and JPEG decoding are performed by the asynchronous pipeline.
 */
bool sign_animation_player_create(lv_obj_t *parent,
                                  int16_t x,
                                  int16_t y,
                                  int16_t width,
                                  int16_t height);

/* Reserve the asynchronous JPEG workers after larger long-lived service
 * stacks have been created, but before the first HTTPS request fragments the
 * internal heap. */
bool sign_animation_player_prepare_pipeline(void);

/* Tokenizes text, queues supported words in source order, and starts playback.
 * Clips use /sdcard/ASL/<clip>/CLIP.AUR. Legacy CLIP.TXT plus loose Fxxx.JPG
 * files remain a migration fallback. Invalid or missing clips are skipped by
 * the worker without blocking LVGL.
 * Each queued clip plays once; Replay restarts that sequence.
 * Skip abandons the current clip and any consecutive entries for the same clip,
 * moving to the next distinct clip. Close cancels without a finished callback.
 * Zero mapped tokens leave the current sequence untouched. Only aliases in
 * the current generated pack registry are accepted; missing assets fail
 * asynchronously and are reported separately from unsupported text.
 * Initial prefill is min(3, clip logical frames). Natural transitions and
 * underrun refill use min(2, remaining clip frames), retaining the displayed
 * slot until replacement. Frames follow absolute monotonic PTS deadlines;
 * an underrun holds the displayed frame. The final frame of the final clip is
 * held for an additional 700 ms after its complete LVGL refresh.
 * One bounded sequence request streams across repeat and distinct-clip
 * boundaries. Future-clip errors are deferred until that clip is reached.
 * Open contention (errno EBUSY) is retried every 20 ms for about five seconds,
 * cancellably; other open failures skip the target clip without retrying.
 * Returns an explicit start result. A successful result means the sequence
 * has been handed to the asynchronous pipeline; it does not mean every SD
 * clip has already rendered.
 */
SignAnimationPlayResult sign_animation_player_play_text(const char *text);

/* Queues an SD asset through the normal asynchronous JPEG path. */
bool sign_animation_player_play_sd_asset(const char *asset_name);

/* Compatibility wrapper for the historical skeletal command. */
bool sign_animation_player_play_sd_skeletal_asset(const char *asset_name);

void sign_animation_player_stop(void);
bool sign_animation_player_is_playing(void);
/* LCD monitor callback, on the LVGL task after a complete software refresh. */
void sign_animation_player_refresh_complete(void);
void sign_animation_player_set_finished_callback(SignAnimationFinishedCallback callback,
                                                   void *user_data);

size_t sign_animation_player_supported_word_count(void);
const char *sign_animation_player_supported_word(size_t index);

#ifdef __cplusplus
}
#endif

#endif /* SIGN_ANIMATION_PLAYER_H */
