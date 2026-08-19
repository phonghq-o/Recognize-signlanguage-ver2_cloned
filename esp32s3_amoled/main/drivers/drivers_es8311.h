
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "driver/gpio.h"
#include "driver/i2c.h"
#include "driver/i2s_std.h"
#include "es8311.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct AudioCodecConfig {
    i2c_port_t i2c_port;
    uint16_t i2c_addr;
    gpio_num_t i2c_sda_pin;
    gpio_num_t i2c_scl_pin;

    i2s_port_t i2s_port;
    gpio_num_t i2s_mclk_pin;
    gpio_num_t i2s_bclk_pin;
    gpio_num_t i2s_ws_pin;
    gpio_num_t i2s_dout_pin;
    gpio_num_t i2s_din_pin;

    uint32_t sample_rate;
    i2s_mclk_multiple_t mclk_multiple;
    int voice_volume;
    es8311_mic_gain_t mic_gain;

    bool enable_power_amp;
    gpio_num_t power_amp_pin;
} AudioCodecConfig;

typedef struct AudioPlaybackStats {
    bool initialized;
    bool tx_preloaded;
    uint32_t preload_bytes;
    uint32_t total_write_bytes;
    uint32_t total_write_calls;
    uint32_t total_write_failures;
} AudioPlaybackStats;

bool audio_codec_driver_init(const AudioCodecConfig *cfg);
bool audio_codec_driver_echo_once(size_t buffer_size, TickType_t timeout_ticks);
bool audio_codec_driver_read_pcm(void *buffer,
                                 size_t buffer_size,
                                 size_t *bytes_read,
                                 TickType_t timeout_ticks);
bool audio_codec_driver_preload_pcm(const uint8_t *pcm_data, size_t pcm_size, size_t *bytes_preloaded);
bool audio_codec_driver_play_pcm(const uint8_t *pcm_data, size_t pcm_size, TickType_t timeout_ticks);
void audio_codec_driver_get_playback_stats(AudioPlaybackStats *out);
bool audio_codec_driver_set_volume(int volume);
int audio_codec_driver_get_volume(void);
bool audio_codec_driver_save_volume_to_nvs(int volume);

#ifdef __cplusplus
}
#endif
