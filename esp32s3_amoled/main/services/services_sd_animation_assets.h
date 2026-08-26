#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SD_ANIMATION_NAME_MAX 24
#define SD_ANIMATION_MAX_FRAMES 32

/*
 * A small, data-only animation file format for the removable microSD card.
 * The first prototype intentionally supports the same compact 2D avatar
 * parameters as the built-in renderer; no video decoder or large frame buffer
 * is required.
 */
typedef struct {
    int16_t left_elbow_x;
    int16_t left_elbow_y;
    int16_t left_hand_x;
    int16_t left_hand_y;
    int16_t right_elbow_x;
    int16_t right_elbow_y;
    int16_t right_hand_x;
    int16_t right_hand_y;
    uint8_t left_shape;
    uint8_t right_shape;
    uint16_t duration_ms;
} SdAnimationFrame;

typedef struct {
    char word[SD_ANIMATION_NAME_MAX];
    size_t frame_count;
    SdAnimationFrame frames[SD_ANIMATION_MAX_FRAMES];
} SdAnimationAsset;

/* Mounts the card at /sdcard. The card stays mounted for future reads. */
bool sd_animation_assets_mount(bool retry_if_previous_mount_failed, uint32_t *mount_ms);
bool sd_animation_assets_is_mounted(void);

/* Creates /sdcard/demo.ani, a small asset intended for timing tests. */
bool sd_animation_assets_seed_demo(uint32_t *write_ms);

/* Loads /sdcard/<name>.ani and reports file read + parse time. */
bool sd_animation_assets_load(const char *name,
                              SdAnimationAsset *out_asset,
                              uint32_t *read_parse_ms,
                              size_t *out_bytes);

#ifdef __cplusplus
}
#endif
