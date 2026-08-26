#ifndef SIGN_ANIMATION_PLAYER_H
#define SIGN_ANIMATION_PLAYER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*SignAnimationFinishedCallback)(void *user_data);

/*
 * Five-word, firmware-resident interpreter prototype.
 *
 * All functions must be called from the LVGL/LCD task.  The animation source
 * is intentionally hidden behind this interface so the procedural keyframes
 * can later be replaced with SD-card clips without changing chat_service.
 */
bool sign_animation_player_create(lv_obj_t *parent,
                                  int16_t x,
                                  int16_t y,
                                  int16_t width,
                                  int16_t height);

/* Tokenizes text, queues supported words in source order, and starts playback.
 * Returns the number of queued signs.  Unknown words are skipped.
 */
size_t sign_animation_player_play_text(const char *text);

/* Loads /sdcard/<asset_name>.ani synchronously on the LCD task and
 * immediately plays it. Intended for the removable-asset prototype. */
bool sign_animation_player_play_sd_asset(const char *asset_name);

void sign_animation_player_stop(void);
bool sign_animation_player_is_playing(void);
void sign_animation_player_set_finished_callback(SignAnimationFinishedCallback callback,
                                                   void *user_data);

size_t sign_animation_player_supported_word_count(void);
const char *sign_animation_player_supported_word(size_t index);

#ifdef __cplusplus
}
#endif

#endif /* SIGN_ANIMATION_PLAYER_H */
