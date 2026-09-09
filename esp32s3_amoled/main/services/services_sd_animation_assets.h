#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SD_ANIMATION_NAME_MAX 24
#define SD_ANIMATION_MAX_FRAMES 32
#define SD_SKELETAL_ANIMATION_MAX_FRAMES 48
#define SD_SKELETAL_HAND_LANDMARKS 21
#define SD_JPEG_CLIP_NAME_MAX 9
#define SD_JPEG_WORD_MAX 24
#define SD_JPEG_FRAME_MAX_BYTES (64U * 1024U)
#define SD_AURA_CONTAINER_VERSION 1
#define SD_AURA_CODEC_BASELINE_JPEG 1
#define SD_AURA_CODEC_RGB565 2
#define SD_AURA_CONTAINER_MAX_FRAMES 999
#define SD_AURA_CONTAINER_MAX_BYTES (2U * 1024U * 1024U)

/*
 * Research-only skeletal SD asset (SignAvatars/WLASL). Coordinates are stage pixels (320 x 220).
 */
typedef struct {
    uint16_t duration_ms;
    int16_t pose[12]; /* left shoulder/elbow/wrist, right shoulder/elbow/wrist */
    int16_t hands[2][SD_SKELETAL_HAND_LANDMARKS][2]; /* left, right; -1 = absent */
} SdSkeletalAnimationFrame;

typedef struct {
    char word[SD_ANIMATION_NAME_MAX];
    size_t frame_count;
    SdSkeletalAnimationFrame frames[SD_SKELETAL_ANIMATION_MAX_FRAMES];
} SdSkeletalAnimationAsset;

/*
 * Pre-rendered avatar clip stored as one indexed container under:
 *   /sdcard/ASL/<clip>/CLIP.AUR
 * Legacy CLIP.TXT plus F000.JPG files remain readable during migration.
 * Clip folder names stay within FAT 8.3 limits.
 */
typedef struct {
    char word[SD_JPEG_WORD_MAX];
    char clip[SD_JPEG_CLIP_NAME_MAX];
    uint16_t width;
    uint16_t height;
    uint16_t frame_count;
    uint16_t frame_ms;
    uint16_t fps_num;
    uint16_t fps_den;
} SdJpegAnimationManifest;

typedef struct {
    uint32_t offset;
    uint32_t length;
} SdAuraFrameIndex;

/*
 * A clip reader owns one open container handle (or the storage lock for the
 * loose-file compatibility path) until sd_animation_assets_close_clip().
 * Only the SD worker task may use this object after opening it.
 */
typedef struct {
    void *file;
    SdAuraFrameIndex *index;
    SdJpegAnimationManifest manifest;
    char clip_name[SD_JPEG_CLIP_NAME_MAX];
    uint32_t file_size;
    uint8_t codec;
    bool container;
    bool storage_lock_held;
    void *owner_task;
} SdJpegClipReader;

/* Mounts the card at /sdcard. The card stays mounted for future reads. */
bool sd_animation_assets_mount(bool retry_if_previous_mount_failed, uint32_t *mount_ms);
bool sd_animation_assets_is_mounted(void);

/* Nonrecursive, nonblocking: false means busy. Never call from an ISR.
 * Only the acquiring task may unlock. SD I/O belongs on a worker, not the UI.
 * Cancel playback through its worker; never close its reader from another task. */
bool sd_animation_assets_lock(void);
void sd_animation_assets_unlock(void);

/* Lists files in a directory on microSD. */
void sd_animation_assets_list_files(const char *dir_path);

/* Scans /sdcard and deletes any legacy .ani files. Returns count of deleted files. */
int sd_animation_assets_purge_old_ani_files(void);

/* Scans /sdcard and deletes any legacy .skl files. Returns count of deleted files. */
int sd_animation_assets_purge_skeletal_files(void);

/* Loads /sdcard/<name>.skl, a packed AURA-SKEL-1 research asset. */
bool sd_animation_assets_load_skeletal(const char *name,
                                       SdSkeletalAnimationAsset *out_asset,
                                       uint32_t *read_ms,
                                       size_t *out_bytes);

/* Returns true when a FAT-safe JPEG clip has a readable manifest. */
bool sd_animation_assets_jpeg_exists(const char *clip_name);

/* Parses /sdcard/ASL/<clip>/CLIP.TXT. */
bool sd_animation_assets_load_jpeg_manifest(
    const char *clip_name,
    SdJpegAnimationManifest *out_manifest,
    uint32_t *read_parse_ms);

/* Opens CLIP.AUR once, falling back only when absent. Returns false immediately
 * on contention; workers may retry after checking cancellation. An opened reader
 * must be closed by the same task before reusing it. Container limits: 320x220,
 * 1..999 frames, <=2 MiB total, <=64 KiB/frame, 0.5..50 fps (20..2000 ms).
 * Zero alignment padding is checked when each frame is read. */
bool sd_animation_assets_open_clip(const char *clip_name,
                                   SdJpegClipReader *out_reader,
                                   uint32_t *open_ms);

/* Reads one frame while retaining the clip's persistent storage handle. */
bool sd_animation_assets_read_clip_frame(SdJpegClipReader *reader,
                                         uint16_t frame_index,
                                         uint8_t *buffer,
                                         size_t buffer_capacity,
                                         size_t *out_bytes,
                                         uint32_t *read_ms);

void sd_animation_assets_close_clip(SdJpegClipReader *reader);

/* Reads one numbered JPEG into a caller-owned compressed-data buffer. */
bool sd_animation_assets_read_jpeg_frame(const char *clip_name,
                                         uint16_t frame_index,
                                         uint8_t *buffer,
                                         size_t buffer_capacity,
                                         size_t *out_bytes,
                                         uint32_t *read_ms);

#ifdef __cplusplus
}
#endif
