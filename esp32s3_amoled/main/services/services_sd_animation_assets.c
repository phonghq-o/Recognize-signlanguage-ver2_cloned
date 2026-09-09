#include "services_sd_animation_assets.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/sdmmc_host.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

#define SD_MOUNT_POINT "/sdcard"

/* Waveshare ESP32-S3-Touch-AMOLED-1.8: 1-bit SDMMC wiring. */
#define SD_PIN_CMD GPIO_NUM_1
#define SD_PIN_CLK GPIO_NUM_2
#define SD_PIN_D0 GPIO_NUM_3
/* One FAT/SDMMC sector keeps the staging allocation viable under the
 * assistive profile's fragmented internal DMA heap. */
#define SD_READ_STAGING_BYTES 512U

static const char *TAG = "AURA_SD_ANIM";
static bool s_mount_attempted = false;
static bool s_mounted = false;
static sdmmc_card_t *s_card = NULL;
static uint8_t *s_read_staging = NULL;
static SemaphoreHandle_t s_storage_mutex = NULL;
static portMUX_TYPE s_storage_init_mux = portMUX_INITIALIZER_UNLOCKED;
#if configSUPPORT_STATIC_ALLOCATION != 1
#error "SD storage requires FreeRTOS static allocation support"
#endif
static StaticSemaphore_t s_storage_mutex_buffer;

static bool ensure_storage_mutex(void)
{
    portENTER_CRITICAL(&s_storage_init_mux);
    if (s_storage_mutex == NULL) {
        s_storage_mutex = xSemaphoreCreateMutexStatic(&s_storage_mutex_buffer);
    }
    portEXIT_CRITICAL(&s_storage_init_mux);
    return s_storage_mutex != NULL;
}

static bool take_storage_lock(void)
{
    if (!ensure_storage_mutex()) {
        errno = ENOMEM;
        return false;
    }
    if (xSemaphoreTake(s_storage_mutex, 0) != pdTRUE) {
        errno = EBUSY;
        return false;
    }
    return true;
}

static void give_storage_lock(void)
{
    if (ensure_storage_mutex() &&
        xSemaphoreGetMutexHolder(s_storage_mutex) == xTaskGetCurrentTaskHandle()) {
        xSemaphoreGive(s_storage_mutex);
    }
}

static bool ensure_read_staging(void)
{
    if (s_read_staging != NULL) {
        return true;
    }
    s_read_staging = (uint8_t *)heap_caps_aligned_alloc(
        4, SD_READ_STAGING_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (s_read_staging == NULL) {
        ESP_LOGE(TAG,
                 "SD read staging allocation failed (%u bytes internal DMA)",
                 (unsigned)SD_READ_STAGING_BYTES);
        return false;
    }
    ESP_LOGI(TAG,
             "SD read staging ready: %u bytes internal DMA",
             (unsigned)SD_READ_STAGING_BYTES);
    return true;
}

static uint32_t read_le16(const uint8_t *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8);
}

static uint32_t read_le32(const uint8_t *data)
{
    return (uint32_t)data[0] |
           ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) |
           ((uint32_t)data[3] << 24);
}

static uint32_t align4(uint32_t value)
{
    return (value + 3U) & ~3U;
}

static bool read_exact(FILE *file, void *buffer, size_t length)
{
    uint8_t *cursor = (uint8_t *)buffer;
    size_t received = 0;
    if (length == 0) {
        return !ferror(file);
    }
    if (!ensure_read_staging()) {
        return false;
    }
    while (received < length) {
        const size_t request = (length - received) < SD_READ_STAGING_BYTES
                                   ? length - received
                                   : SD_READ_STAGING_BYTES;
        const size_t actual = fread(s_read_staging, 1, request, file);
        if (actual == 0) {
            return false;
        }
        memcpy(cursor + received, s_read_staging, actual);
        received += actual;
    }
    return !ferror(file);
}

typedef struct __attribute__((packed)) {
    char magic[12];
    char word[SD_ANIMATION_NAME_MAX];
    uint16_t frame_count;
} SdSkeletalFileHeader;

static bool valid_asset_name(const char *name)
{
    if (name == NULL || name[0] == '\0' || strlen(name) >= SD_ANIMATION_NAME_MAX) {
        return false;
    }
    for (const char *cursor = name; *cursor != '\0'; ++cursor) {
        const char value = *cursor;
        if (!((value >= 'a' && value <= 'z') ||
              (value >= 'A' && value <= 'Z') ||
              (value >= '0' && value <= '9') || value == '_' || value == '-')) {
            return false;
        }
    }
    return true;
}

static bool valid_jpeg_clip_name(const char *name)
{
    const size_t length = name == NULL ? 0 : strlen(name);
    if (length == 0 || length >= SD_JPEG_CLIP_NAME_MAX) {
        return false;
    }
    for (const unsigned char *cursor = (const unsigned char *)name;
         *cursor != '\0'; ++cursor) {
        if (!((*cursor >= 'a' && *cursor <= 'z') ||
              (*cursor >= 'A' && *cursor <= 'Z') ||
              (*cursor >= '0' && *cursor <= '9'))) {
            return false;
        }
    }
    return true;
}

static bool make_jpeg_path(char *path,
                           size_t path_size,
                           const char *clip_name,
                           const char *leaf_name)
{
    if (path == NULL || leaf_name == NULL ||
        !valid_jpeg_clip_name(clip_name)) {
        return false;
    }
    const int length = snprintf(path,
                                path_size,
                                SD_MOUNT_POINT "/ASL/%s/%s",
                                clip_name,
                                leaf_name);
    return length > 0 && (size_t)length < path_size;
}

bool sd_animation_assets_mount(bool retry_if_previous_mount_failed, uint32_t *mount_ms)
{
    if (mount_ms != NULL) {
        *mount_ms = 0;
    }
    if (__atomic_load_n(&s_mounted, __ATOMIC_ACQUIRE)) {
        return true;
    }
    if (!take_storage_lock()) {
        return false;
    }
    if (__atomic_load_n(&s_mounted, __ATOMIC_ACQUIRE)) {
        give_storage_lock();
        return true;
    }
    if (s_mount_attempted && !retry_if_previous_mount_failed) {
        give_storage_lock();
        return false;
    }
    s_mount_attempted = true;

    const int64_t started_us = esp_timer_get_time();
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.clk = SD_PIN_CLK;
    slot.cmd = SD_PIN_CMD;
    slot.d0 = SD_PIN_D0;
    slot.d1 = GPIO_NUM_NC;
    slot.d2 = GPIO_NUM_NC;
    slot.d3 = GPIO_NUM_NC;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    const esp_vfs_fat_mount_config_t mount_config = {
        .format_if_mount_failed = false,
        .max_files = 3,
        .allocation_unit_size = 16 * 1024,
    };
    const esp_err_t result = esp_vfs_fat_sdmmc_mount(SD_MOUNT_POINT,
                                                      &host,
                                                      &slot,
                                                      &mount_config,
                                                      &s_card);
    const uint32_t elapsed_ms = (uint32_t)((esp_timer_get_time() - started_us) / 1000);
    if (mount_ms != NULL) {
        *mount_ms = elapsed_ms;
    }
    if (result != ESP_OK) {
        s_card = NULL;
        ESP_LOGE(TAG,
                 "microSD mount failed after %u ms: %s. Insert a FAT32 card and retry.",
                 (unsigned)elapsed_ms,
                 esp_err_to_name(result));
        give_storage_lock();
        return false;
    }

    __atomic_store_n(&s_mounted, true, __ATOMIC_RELEASE);
    ESP_LOGI(TAG,
             "microSD mounted in %u ms (capacity=%llu MB, mount=%s)",
             (unsigned)elapsed_ms,
             (unsigned long long)(s_card->csd.capacity / 2048ULL),
             SD_MOUNT_POINT);
    give_storage_lock();
    return true;
}

bool sd_animation_assets_is_mounted(void)
{
    return __atomic_load_n(&s_mounted, __ATOMIC_ACQUIRE);
}

bool sd_animation_assets_lock(void)
{
    return take_storage_lock();
}

void sd_animation_assets_unlock(void)
{
    give_storage_lock();
}

void sd_animation_assets_list_files(const char *dir_path)
{
    const char *target = (dir_path != NULL && dir_path[0] != '\0') ? dir_path : SD_MOUNT_POINT;
    if (!sd_animation_assets_mount(false, NULL)) {
        printf("microSD is not mounted.\n");
        return;
    }
    if (!take_storage_lock()) {
        printf("microSD storage is busy.\n");
        return;
    }
    DIR *dir = opendir(target);
    if (dir == NULL) {
        printf("Could not open directory %s (errno=%d)\n", target, errno);
        give_storage_lock();
        return;
    }
    printf("Listing directory: %s\n", target);
    struct dirent *ent;
    size_t count = 0;
    while ((ent = readdir(dir)) != NULL) {
        printf("  %s%s\n", ent->d_name, (ent->d_type == DT_DIR) ? "/" : "");
        ++count;
    }
    closedir(dir);
    give_storage_lock();
    printf("Total entries: %u\n", (unsigned)count);
}

int sd_animation_assets_purge_old_ani_files(void)
{
    if (!sd_animation_assets_mount(false, NULL)) {
        ESP_LOGE(TAG, "microSD is not mounted");
        return -1;
    }
    if (!take_storage_lock()) {
        ESP_LOGE(TAG, "microSD storage is busy");
        return -1;
    }
    DIR *dir = opendir(SD_MOUNT_POINT);
    if (dir == NULL) {
        ESP_LOGE(TAG, "Could not open %s (errno=%d)", SD_MOUNT_POINT, errno);
        give_storage_lock();
        return -1;
    }
    struct dirent *ent;
    int deleted = 0;
    while ((ent = readdir(dir)) != NULL) {
        const size_t len = strlen(ent->d_name);
        if (len > 4 && strcasecmp(ent->d_name + len - 4, ".ani") == 0) {
            char filepath[128];
            snprintf(filepath, sizeof(filepath), "%s/%s", SD_MOUNT_POINT, ent->d_name);
            if (unlink(filepath) == 0) {
                ESP_LOGI(TAG, "Purged legacy animation: %s", filepath);
                ++deleted;
            } else {
                ESP_LOGE(TAG, "Failed to delete %s (errno=%d)", filepath, errno);
            }
        }
    }
    closedir(dir);
    give_storage_lock();
    ESP_LOGI(TAG, "Purged %d legacy .ani file(s) from microSD", deleted);
    return deleted;
}

int sd_animation_assets_purge_skeletal_files(void)
{
    if (!sd_animation_assets_mount(false, NULL)) {
        ESP_LOGE(TAG, "microSD is not mounted");
        return -1;
    }
    if (!take_storage_lock()) {
        ESP_LOGE(TAG, "microSD storage is busy");
        return -1;
    }
    DIR *dir = opendir(SD_MOUNT_POINT);
    if (dir == NULL) {
        ESP_LOGE(TAG, "Could not open %s (errno=%d)", SD_MOUNT_POINT, errno);
        give_storage_lock();
        return -1;
    }
    struct dirent *ent;
    int deleted = 0;
    while ((ent = readdir(dir)) != NULL) {
        const size_t len = strlen(ent->d_name);
        if (len > 4 && strcasecmp(ent->d_name + len - 4, ".skl") == 0) {
            char filepath[128];
            snprintf(filepath, sizeof(filepath), "%s/%s", SD_MOUNT_POINT, ent->d_name);
            if (unlink(filepath) == 0) {
                ESP_LOGI(TAG, "Purged skeletal file: %s", filepath);
                ++deleted;
            } else {
                ESP_LOGE(TAG, "Failed to delete %s (errno=%d)", filepath, errno);
            }
        }
    }
    closedir(dir);
    give_storage_lock();
    ESP_LOGI(TAG, "Purged %d skeletal .skl file(s) from microSD", deleted);
    return deleted;
}

static bool load_skeletal_unlocked(const char *name,
                                       SdSkeletalAnimationAsset *out_asset,
                                       uint32_t *read_ms,
                                       size_t *out_bytes)
{
    if (read_ms != NULL) {
        *read_ms = 0;
    }
    if (out_bytes != NULL) {
        *out_bytes = 0;
    }
    if (out_asset == NULL || !valid_asset_name(name)) {
        return false;
    }

    char path[64] = {};
    const int path_length = snprintf(path, sizeof(path), "%s/%s.skl", SD_MOUNT_POINT, name);
    if (path_length <= 0 || (size_t)path_length >= sizeof(path)) {
        return false;
    }
    const int64_t started_us = esp_timer_get_time();
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        ESP_LOGE(TAG, "Could not open %s: errno=%d", path, errno);
        return false;
    }

    SdSkeletalFileHeader header = {};
    if (fread(&header, 1, sizeof(header), file) != sizeof(header) ||
        memcmp(header.magic, "AURA-SKEL-1", 11) != 0 ||
        memchr(header.word, '\0', sizeof(header.word)) == NULL ||
        header.frame_count == 0 || header.frame_count > SD_SKELETAL_ANIMATION_MAX_FRAMES) {
        ESP_LOGE(TAG, "%s is not a valid AURA-SKEL-1 asset", path);
        fclose(file);
        return false;
    }
    memset(out_asset, 0, sizeof(*out_asset));
    strlcpy(out_asset->word, header.word, sizeof(out_asset->word));
    out_asset->frame_count = header.frame_count;
    const size_t expected = out_asset->frame_count * sizeof(out_asset->frames[0]);
    const size_t actual = fread(out_asset->frames, 1, expected, file);
    const bool read_ok = !ferror(file);
    const int close_result = fclose(file);
    const uint32_t elapsed_ms = (uint32_t)((esp_timer_get_time() - started_us) / 1000);
    if (actual != expected || !read_ok || close_result != 0) {
        ESP_LOGE(TAG, "%s is truncated (%u/%u bytes)", path, (unsigned)actual, (unsigned)expected);
        return false;
    }
    if (read_ms != NULL) {
        *read_ms = elapsed_ms;
    }
    if (out_bytes != NULL) {
        *out_bytes = sizeof(header) + actual;
    }
    ESP_LOGI(TAG, "Loaded %s: %u bytes, %u skeletal frames, read=%u ms", path,
             (unsigned)(sizeof(header) + actual), (unsigned)out_asset->frame_count,
             (unsigned)elapsed_ms);
    return true;
}

bool sd_animation_assets_jpeg_exists(const char *clip_name)
{
    if (!valid_jpeg_clip_name(clip_name) ||
        !sd_animation_assets_mount(false, NULL)) {
        return false;
    }
    if (!take_storage_lock()) {
        return false;
    }
    char path[72] = {};
    if (!make_jpeg_path(path, sizeof(path), clip_name, "CLIP.AUR")) {
        give_storage_lock();
        return false;
    }
    FILE *file = fopen(path, "rb");
    if (file != NULL) {
        fclose(file);
        give_storage_lock();
        return true;
    }
    if (!make_jpeg_path(path, sizeof(path), clip_name, "CLIP.TXT")) {
        give_storage_lock();
        return false;
    }
    file = fopen(path, "rb");
    if (file != NULL) {
        fclose(file);
    }
    give_storage_lock();
    return file != NULL;
}

static bool load_jpeg_manifest_unlocked(
    const char *clip_name,
    SdJpegAnimationManifest *out_manifest,
    uint32_t *read_parse_ms)
{
    if (read_parse_ms != NULL) {
        *read_parse_ms = 0;
    }
    if (out_manifest == NULL || !valid_jpeg_clip_name(clip_name)) {
        return false;
    }

    char path[72] = {};
    if (!make_jpeg_path(path, sizeof(path), clip_name, "CLIP.TXT")) {
        return false;
    }
    const int64_t started_us = esp_timer_get_time();
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        ESP_LOGE(TAG, "Could not open JPEG manifest %s: errno=%d", path, errno);
        return false;
    }

    SdJpegAnimationManifest manifest = {};
    strlcpy(manifest.clip, clip_name, sizeof(manifest.clip));
    bool has_magic = false;
    bool has_word = false;
    bool has_size = false;
    bool has_frames = false;
    bool has_frame_ms = false;
    bool has_fps_num = false;
    bool has_fps_den = false;
    unsigned seen = 0;
    bool parse_ok = true;
    char line[128] = {};
    while (fgets(line, sizeof(line), file) != NULL) {
        if (strchr(line, '\n') == NULL && !feof(file)) { parse_ok = false; break; }
        size_t line_length = strlen(line);
        while (line_length && (line[line_length - 1] == '\r' || line[line_length - 1] == '\n'))
            line[--line_length] = '\0';
        if (strchr(line, '\r') != NULL) { parse_ok = false; break; }
        /* Generated loose packs carry provenance, which is not playback data.
         * Parse it separately: dataset IDs can exceed the numeric token width. */
        if (strncmp(line, "SOURCE ", 7) == 0) {
            if ((seen & (1U << 8)) || line[7] == '\0') { parse_ok = false; break; }
            for (const unsigned char *p = (const unsigned char *)line + 7; *p; ++p) {
                if (*p < 33 || *p > 126) { parse_ok = false; break; }
            }
            if (!parse_ok) break;
            seen |= 1U << 8;
            continue;
        }
        char key[16] = {}, first[32] = {}, second[32] = {}, extra;
        const int tokens = sscanf(line, "%15s %31s %31s %c", key, first, second, &extra);
        if (tokens <= 0) continue;
        static const char *keys[] = {"AURA-JPG-1", "WORD", "CLIP", "SIZE", "FRAMES",
                                     "FRAME_MS", "FPS_NUM", "FPS_DEN"};
        unsigned field = 0;
        while (field < 8 && strcmp(key, keys[field]) != 0) ++field;
        if (field == 8 || (seen & (1U << field)) ||
            tokens != (field == 0 ? 1 : field == 3 ? 3 : 2)) {
            parse_ok = false; break;
        }
        seen |= 1U << field;
        if ((field == 1 && (!valid_asset_name(first) || strlen(first) >= SD_JPEG_WORD_MAX)) ||
            (field == 2 && !valid_jpeg_clip_name(first))) { parse_ok = false; break; }
        unsigned long numbers[2] = {0};
        if (field >= 3) {
            const char *values[] = {first, second};
            for (unsigned i = 0; i < (field == 3 ? 2U : 1U); ++i) {
                char *end = NULL;
                errno = 0;
                const unsigned long number = strtoul(values[i], &end, 10);
                numbers[i] = number;
                if (values[i][0] < '0' || values[i][0] > '9' || *end || errno ||
                    number == 0 || number > UINT16_MAX) parse_ok = false;
            }
            if (!parse_ok) break;
        }
        if (field == 0) {
            has_magic = true;
        } else if (field == 1) {
            strlcpy(manifest.word, first, sizeof(manifest.word));
            has_word = true;
        } else if (field == 2) {
            if (strcasecmp(first, clip_name) != 0) { parse_ok = false; break; }
        } else if (field == 3) {
            manifest.width = (uint16_t)numbers[0];
            manifest.height = (uint16_t)numbers[1];
            has_size = true;
        } else if (field == 4) {
            manifest.frame_count = (uint16_t)numbers[0];
            has_frames = numbers[0] <= SD_AURA_CONTAINER_MAX_FRAMES;
        } else if (field == 5) {
            manifest.frame_ms = (uint16_t)numbers[0];
            has_frame_ms = numbers[0] >= 20 && numbers[0] <= 2000;
        } else if (field == 6) {
            manifest.fps_num = (uint16_t)numbers[0];
            has_fps_num = true;
        } else if (field == 7) {
            manifest.fps_den = (uint16_t)numbers[0];
            has_fps_den = true;
        }
    }
    const bool read_error = ferror(file) != 0;
    const int close_result = fclose(file);
    const uint32_t elapsed_ms =
        (uint32_t)((esp_timer_get_time() - started_us) / 1000);
    if (read_parse_ms != NULL) {
        *read_parse_ms = elapsed_ms;
    }
    if (!has_fps_num && !has_fps_den && has_frame_ms) {
        manifest.fps_num = 1000;
        manifest.fps_den = manifest.frame_ms;
        has_fps_num = true;
        has_fps_den = true;
    }
    if (!parse_ok || read_error || close_result != 0 || !has_magic || !has_word || !has_size ||
        !has_frames || !has_frame_ms || !has_fps_num || !has_fps_den ||
        manifest.width != 320 || manifest.height != 220 ||
        2U * manifest.fps_num < manifest.fps_den ||
        manifest.fps_num > 50U * manifest.fps_den ||
        manifest.frame_ms != (1000U * manifest.fps_den + manifest.fps_num / 2U) / manifest.fps_num) {
        ESP_LOGE(TAG, "Invalid or incomplete JPEG manifest %s", path);
        return false;
    }

    *out_manifest = manifest;
    ESP_LOGI(TAG,
             "Loaded JPEG manifest %s: %s, %ux%u, %u frames @ %u ms",
             path,
             manifest.word,
             (unsigned)manifest.width,
             (unsigned)manifest.height,
             (unsigned)manifest.frame_count,
             (unsigned)manifest.frame_ms);
    return true;
}

static bool parse_aura_container(FILE *file,
                                 const char *clip_name,
                                 SdJpegClipReader *reader)
{
    uint8_t header[16] = {};
    if (!read_exact(file, header, sizeof(header)) ||
        memcmp(header, "AURA", 4) != 0 ||
        header[4] != SD_AURA_CONTAINER_VERSION ||
        header[5] != SD_AURA_CODEC_BASELINE_JPEG) {
        return false;
    }

    const uint16_t width = (uint16_t)read_le16(&header[6]);
    const uint16_t height = (uint16_t)read_le16(&header[8]);
    const uint16_t frame_count = (uint16_t)read_le16(&header[10]);
    const uint16_t fps_num = (uint16_t)read_le16(&header[12]);
    const uint16_t fps_den = (uint16_t)read_le16(&header[14]);
    if (width != 320 || height != 220 || frame_count == 0 ||
        frame_count > SD_AURA_CONTAINER_MAX_FRAMES || fps_num == 0 ||
        fps_den == 0 || 2U * fps_num < fps_den || fps_num > 50U * fps_den) {
        return false;
    }

    if (fseek(file, 0, SEEK_END) != 0) {
        return false;
    }
    const long file_size = ftell(file);
    if (file_size <= 0 || (unsigned long)file_size > SD_AURA_CONTAINER_MAX_BYTES ||
        fseek(file, 16, SEEK_SET) != 0) {
        return false;
    }

    const size_t index_bytes = (size_t)frame_count * sizeof(SdAuraFrameIndex);
    SdAuraFrameIndex *index = (SdAuraFrameIndex *)heap_caps_aligned_alloc(
        4, index_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (index == NULL) {
        return false;
    }

    uint32_t expected_offset = align4(16U + (uint32_t)index_bytes);
    bool valid = true;
    for (uint16_t frame = 0; frame < frame_count; ++frame) {
        uint8_t entry[8] = {};
        if (!read_exact(file, entry, sizeof(entry))) {
            valid = false;
            break;
        }
        index[frame].offset = read_le32(&entry[0]);
        index[frame].length = read_le32(&entry[4]);
        if (index[frame].offset != expected_offset ||
            index[frame].length == 0 ||
            index[frame].length > SD_JPEG_FRAME_MAX_BYTES ||
            index[frame].offset > (uint32_t)file_size ||
            index[frame].length > (uint32_t)file_size - index[frame].offset) {
            valid = false;
            break;
        }
        expected_offset = align4(index[frame].offset + index[frame].length);
    }
    if (expected_offset != (uint32_t)file_size) {
        valid = false;
    }
    if (!valid) {
        free(index);
        return false;
    }

    memset(reader, 0, sizeof(*reader));
    strlcpy(reader->clip_name, clip_name, sizeof(reader->clip_name));
    strlcpy(reader->manifest.clip, clip_name, sizeof(reader->manifest.clip));
    strlcpy(reader->manifest.word, clip_name, sizeof(reader->manifest.word));
    reader->manifest.width = width;
    reader->manifest.height = height;
    reader->manifest.frame_count = frame_count;
    reader->manifest.fps_num = fps_num;
    reader->manifest.fps_den = fps_den;
    const uint32_t rounded_ms =
        ((uint32_t)1000U * fps_den + fps_num / 2U) / fps_num;
    reader->manifest.frame_ms = (uint16_t)rounded_ms;
    reader->index = index;
    reader->file_size = (uint32_t)file_size;
    reader->codec = header[5];
    reader->container = true;
    reader->file = file;
    return true;
}

bool sd_animation_assets_open_clip(const char *clip_name,
                                   SdJpegClipReader *out_reader,
                                   uint32_t *open_ms)
{
    if (open_ms != NULL) {
        *open_ms = 0;
    }
    if (out_reader == NULL || !valid_jpeg_clip_name(clip_name) ||
        !sd_animation_assets_mount(false, NULL)) {
        return false;
    }

    const int64_t started_us = esp_timer_get_time();
    memset(out_reader, 0, sizeof(*out_reader));
    if (!take_storage_lock()) {
        return false;
    }

    char container_path[72] = {};
    if (!make_jpeg_path(container_path,
                        sizeof(container_path),
                        clip_name,
                        "CLIP.AUR")) {
        give_storage_lock();
        return false;
    }
    FILE *file = fopen(container_path, "rb");
    if (file != NULL) {
        if (!parse_aura_container(file, clip_name, out_reader)) {
            fclose(file);
            give_storage_lock();
            ESP_LOGE(TAG, "Invalid AURA container %s", container_path);
            return false;
        }
        out_reader->storage_lock_held = true;
        out_reader->owner_task = xTaskGetCurrentTaskHandle();
        if (open_ms != NULL) {
            *open_ms = (uint32_t)((esp_timer_get_time() - started_us) / 1000);
        }
        return true;
    }

    /* Compatibility path for cards that have not yet been repacked. */
    SdJpegAnimationManifest manifest = {};
    if (errno != ENOENT || !load_jpeg_manifest_unlocked(clip_name, &manifest, NULL)) {
        give_storage_lock();
        return false;
    }
    strlcpy(out_reader->clip_name, clip_name, sizeof(out_reader->clip_name));
    out_reader->manifest = manifest;
    out_reader->container = false;
    out_reader->storage_lock_held = true;
    out_reader->owner_task = xTaskGetCurrentTaskHandle();
    if (open_ms != NULL) {
        *open_ms = (uint32_t)((esp_timer_get_time() - started_us) / 1000);
    }
    return true;
}

bool sd_animation_assets_read_clip_frame(SdJpegClipReader *reader,
                                         uint16_t frame_index,
                                         uint8_t *buffer,
                                         size_t buffer_capacity,
                                         size_t *out_bytes,
                                         uint32_t *read_ms)
{
    if (out_bytes != NULL) {
        *out_bytes = 0;
    }
    if (read_ms != NULL) {
        *read_ms = 0;
    }
    if (reader == NULL || !reader->storage_lock_held || buffer == NULL ||
        reader->owner_task != xTaskGetCurrentTaskHandle() ||
        frame_index >= reader->manifest.frame_count) {
        return false;
    }

    const int64_t started_us = esp_timer_get_time();
    FILE *file = (FILE *)reader->file;
    bool close_after_read = false;
    size_t expected = 0;
    if (reader->container) {
        if (reader->index == NULL || file == NULL) {
            return false;
        }
        expected = reader->index[frame_index].length;
        if (ftell(file) != (long)reader->index[frame_index].offset &&
            fseek(file, (long)reader->index[frame_index].offset, SEEK_SET) != 0) {
            return false;
        }
    } else {
        char leaf[13] = {};
        char path[72] = {};
        snprintf(leaf, sizeof(leaf), "F%03u.JPG", (unsigned)frame_index);
        if (!make_jpeg_path(path, sizeof(path), reader->clip_name, leaf)) {
            return false;
        }
        file = fopen(path, "rb");
        if (file == NULL || fseek(file, 0, SEEK_END) != 0) {
            if (file != NULL) {
                fclose(file);
            }
            return false;
        }
        const long size = ftell(file);
        if (size <= 0 || (unsigned long)size > SIZE_MAX ||
            fseek(file, 0, SEEK_SET) != 0) {
            fclose(file);
            return false;
        }
        expected = (size_t)size;
        close_after_read = true;
    }

    if (expected == 0 || expected > SD_JPEG_FRAME_MAX_BYTES || expected > buffer_capacity ||
        !read_exact(file, buffer, expected)) {
        if (close_after_read) {
            fclose(file);
        }
        return false;
    }
    if (reader->container) {
        uint8_t padding[3] = {0};
        const size_t pad = align4((uint32_t)expected) - expected;
        if (!read_exact(file, padding, pad) || padding[0] || padding[1] || padding[2]) {
            return false;
        }
    }
    if (close_after_read && fclose(file) != 0) {
        return false;
    }
    if (out_bytes != NULL) {
        *out_bytes = expected;
    }
    if (read_ms != NULL) {
        *read_ms = (uint32_t)((esp_timer_get_time() - started_us) / 1000);
    }
    return true;
}

void sd_animation_assets_close_clip(SdJpegClipReader *reader)
{
    if (reader == NULL || (reader->storage_lock_held &&
        reader->owner_task != xTaskGetCurrentTaskHandle())) {
        return;
    }
    if (reader->file != NULL) {
        fclose((FILE *)reader->file);
    }
    free(reader->index);
    if (reader->storage_lock_held) {
        give_storage_lock();
    }
    memset(reader, 0, sizeof(*reader));
}

static bool read_jpeg_frame_unlocked(const char *clip_name,
                                         uint16_t frame_index,
                                         uint8_t *buffer,
                                         size_t buffer_capacity,
                                         size_t *out_bytes,
                                         uint32_t *read_ms)
{
    if (out_bytes != NULL) {
        *out_bytes = 0;
    }
    if (read_ms != NULL) {
        *read_ms = 0;
    }
    if (buffer == NULL || buffer_capacity == 0 || frame_index > 999 ||
        !valid_jpeg_clip_name(clip_name)) {
        return false;
    }

    char leaf[13] = {};
    snprintf(leaf, sizeof(leaf), "F%03u.JPG", (unsigned)frame_index);
    char path[72] = {};
    if (!make_jpeg_path(path, sizeof(path), clip_name, leaf)) {
        return false;
    }

    const int64_t started_us = esp_timer_get_time();
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        ESP_LOGE(TAG, "Could not open JPEG frame %s: errno=%d", path, errno);
        return false;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return false;
    }
    const long file_size = ftell(file);
    if (file_size <= 0 || (size_t)file_size > SD_JPEG_FRAME_MAX_BYTES ||
        (size_t)file_size > buffer_capacity ||
        fseek(file, 0, SEEK_SET) != 0) {
        ESP_LOGE(TAG,
                 "JPEG frame %s is invalid or exceeds %u bytes",
                 path,
                 (unsigned)buffer_capacity);
        fclose(file);
        return false;
    }
    const bool read_ok = read_exact(file, buffer, (size_t)file_size);
    const size_t actual = read_ok ? (size_t)file_size : 0;
    const int close_result = fclose(file);
    const uint32_t elapsed_ms =
        (uint32_t)((esp_timer_get_time() - started_us) / 1000);
    if (actual != (size_t)file_size || close_result != 0) {
        ESP_LOGE(TAG, "Short read for JPEG frame %s", path);
        return false;
    }
    if (out_bytes != NULL) {
        *out_bytes = actual;
    }
    if (read_ms != NULL) {
        *read_ms = elapsed_ms;
    }
    return true;
}

bool sd_animation_assets_load_skeletal(const char *name, SdSkeletalAnimationAsset *asset,
                                      uint32_t *read_ms, size_t *out_bytes)
{
    if (read_ms) *read_ms = 0;
    if (out_bytes) *out_bytes = 0;
    if (!sd_animation_assets_mount(false, NULL) || !take_storage_lock()) return false;
    const bool ok = load_skeletal_unlocked(name, asset, read_ms, out_bytes);
    give_storage_lock();
    return ok;
}

bool sd_animation_assets_load_jpeg_manifest(const char *name, SdJpegAnimationManifest *manifest,
                                           uint32_t *read_ms)
{
    if (read_ms) *read_ms = 0;
    if (!sd_animation_assets_mount(false, NULL) || !take_storage_lock()) return false;
    const bool ok = load_jpeg_manifest_unlocked(name, manifest, read_ms);
    give_storage_lock();
    return ok;
}

bool sd_animation_assets_read_jpeg_frame(const char *name, uint16_t frame, uint8_t *buffer,
                                        size_t capacity, size_t *out_bytes, uint32_t *read_ms)
{
    if (read_ms) *read_ms = 0;
    if (out_bytes) *out_bytes = 0;
    if (!sd_animation_assets_mount(false, NULL) || !take_storage_lock()) return false;
    const bool ok = read_jpeg_frame_unlocked(name, frame, buffer, capacity, out_bytes, read_ms);
    give_storage_lock();
    return ok;
}
