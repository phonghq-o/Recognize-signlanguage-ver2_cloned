#include "services_sd_animation_assets.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "driver/sdmmc_host.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

#define SD_MOUNT_POINT "/sdcard"

/* Waveshare ESP32-S3-Touch-AMOLED-1.8: 1-bit SDMMC wiring. */
#define SD_PIN_CMD GPIO_NUM_1
#define SD_PIN_CLK GPIO_NUM_2
#define SD_PIN_D0 GPIO_NUM_3

static const char *TAG = "AURA_SD_ANIM";
static bool s_mount_attempted = false;
static bool s_mounted = false;
static sdmmc_card_t *s_card = NULL;

static const char k_demo_asset[] =
    "AURA-SANIM-1\n"
    "WORD SD-DEMO\n"
    "FRAME 220 126 142 132 184 194 116 198 76 0 0\n"
    "FRAME 280 126 142 132 184 212 96 236 76 0 0\n"
    "FRAME 280 126 142 132 184 204 90 256 84 0 0\n"
    "FRAME 240 126 142 132 184 212 96 236 76 0 0\n"
    "FRAME 300 126 142 132 184 194 142 188 184 0 0\n";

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

bool sd_animation_assets_mount(bool retry_if_previous_mount_failed, uint32_t *mount_ms)
{
    if (mount_ms != NULL) {
        *mount_ms = 0;
    }
    if (s_mounted) {
        return true;
    }
    if (s_mount_attempted && !retry_if_previous_mount_failed) {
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
        return false;
    }

    s_mounted = true;
    ESP_LOGI(TAG,
             "microSD mounted in %u ms (capacity=%llu MB, mount=%s)",
             (unsigned)elapsed_ms,
             (unsigned long long)(s_card->csd.capacity / 2048ULL),
             SD_MOUNT_POINT);
    return true;
}

bool sd_animation_assets_is_mounted(void)
{
    return s_mounted;
}

bool sd_animation_assets_seed_demo(uint32_t *write_ms)
{
    if (write_ms != NULL) {
        *write_ms = 0;
    }
    if (!sd_animation_assets_mount(true, NULL)) {
        return false;
    }
    const int64_t started_us = esp_timer_get_time();
    /* FATFS is currently configured for 8.3 filenames, hence .ani. */
    const char *const path = SD_MOUNT_POINT "/demo.ani";
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        ESP_LOGE(TAG, "Could not create %s: errno=%d", path, errno);
        return false;
    }
    const size_t expected = sizeof(k_demo_asset) - 1;
    const size_t written = fwrite(k_demo_asset, 1, expected, file);
    const int close_result = fclose(file);
    const uint32_t elapsed_ms = (uint32_t)((esp_timer_get_time() - started_us) / 1000);
    if (write_ms != NULL) {
        *write_ms = elapsed_ms;
    }
    if (written != expected || close_result != 0) {
        ESP_LOGE(TAG, "Could not finish %s write (%u/%u bytes, errno=%d)",
                 path, (unsigned)written, (unsigned)expected, errno);
        return false;
    }
    ESP_LOGI(TAG, "Wrote %u-byte SD demo asset in %u ms", (unsigned)written, (unsigned)elapsed_ms);
    return true;
}

bool sd_animation_assets_load(const char *name,
                              SdAnimationAsset *out_asset,
                              uint32_t *read_parse_ms,
                              size_t *out_bytes)
{
    if (read_parse_ms != NULL) {
        *read_parse_ms = 0;
    }
    if (out_bytes != NULL) {
        *out_bytes = 0;
    }
    if (out_asset == NULL) {
        ESP_LOGE(TAG, "No output buffer was supplied for SD animation load");
        return false;
    }
    if (!valid_asset_name(name)) {
        ESP_LOGE(TAG, "Invalid SD animation name '%s'", name == NULL ? "(null)" : name);
        return false;
    }
    if (!sd_animation_assets_mount(false, NULL)) {
        ESP_LOGE(TAG, "microSD is not mounted; run 'sd mount' or 'sd seed' first");
        return false;
    }

    char path[64] = {};
    const int path_length = snprintf(path, sizeof(path), "%s/%s.ani", SD_MOUNT_POINT, name);
    if (path_length <= 0 || (size_t)path_length >= sizeof(path)) {
        return false;
    }

    const int64_t started_us = esp_timer_get_time();
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        ESP_LOGE(TAG, "Could not open %s: errno=%d. Run 'sd seed' first.", path, errno);
        return false;
    }

    SdAnimationAsset asset = {};
    char line[160] = {};
    if (fgets(line, sizeof(line), file) == NULL || strcmp(line, "AURA-SANIM-1\n") != 0) {
        ESP_LOGE(TAG, "%s is not an AURA-SANIM-1 asset", path);
        fclose(file);
        return false;
    }

    size_t bytes = strlen(line);
    bool has_word = false;
    while (fgets(line, sizeof(line), file) != NULL) {
        bytes += strlen(line);
        if (strncmp(line, "WORD ", 5) == 0) {
            char word[SD_ANIMATION_NAME_MAX] = {};
            if (sscanf(line + 5, "%23s", word) == 1) {
                strlcpy(asset.word, word, sizeof(asset.word));
                has_word = true;
            }
            continue;
        }
        if (strncmp(line, "FRAME ", 6) != 0 || asset.frame_count >= SD_ANIMATION_MAX_FRAMES) {
            continue;
        }

        int duration = 0;
        int lex = 0;
        int ley = 0;
        int lhx = 0;
        int lhy = 0;
        int rex = 0;
        int rey = 0;
        int rhx = 0;
        int rhy = 0;
        int left_shape = 0;
        int right_shape = 0;
        if (sscanf(line + 6,
                   "%d %d %d %d %d %d %d %d %d %d %d",
                   &duration, &lex, &ley, &lhx, &lhy, &rex, &rey, &rhx, &rhy,
                   &left_shape, &right_shape) != 11 ||
            duration <= 0 || duration > 5000 || left_shape < 0 || left_shape > 5 ||
            right_shape < 0 || right_shape > 5) {
            ESP_LOGE(TAG, "Invalid FRAME in %s", path);
            fclose(file);
            return false;
        }
        SdAnimationFrame *frame = &asset.frames[asset.frame_count++];
        frame->duration_ms = (uint16_t)duration;
        frame->left_elbow_x = (int16_t)lex;
        frame->left_elbow_y = (int16_t)ley;
        frame->left_hand_x = (int16_t)lhx;
        frame->left_hand_y = (int16_t)lhy;
        frame->right_elbow_x = (int16_t)rex;
        frame->right_elbow_y = (int16_t)rey;
        frame->right_hand_x = (int16_t)rhx;
        frame->right_hand_y = (int16_t)rhy;
        frame->left_shape = (uint8_t)left_shape;
        frame->right_shape = (uint8_t)right_shape;
    }
    fclose(file);

    const uint32_t elapsed_ms = (uint32_t)((esp_timer_get_time() - started_us) / 1000);
    if (read_parse_ms != NULL) {
        *read_parse_ms = elapsed_ms;
    }
    if (out_bytes != NULL) {
        *out_bytes = bytes;
    }
    if (!has_word || asset.frame_count == 0) {
        ESP_LOGE(TAG, "%s has no WORD or FRAME entries", path);
        return false;
    }
    *out_asset = asset;
    ESP_LOGI(TAG,
             "Loaded %s: %u bytes, %u frames, read+parse=%u ms",
             path,
             (unsigned)bytes,
             (unsigned)asset.frame_count,
             (unsigned)elapsed_ms);
    return true;
}
