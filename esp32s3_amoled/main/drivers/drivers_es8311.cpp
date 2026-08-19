#include "drivers_es8311.h"

#include <stdlib.h>
#include <string.h>

#include "esp_check.h"
#include "esp_log.h"
#include "es8311.h"
#include "nvs.h"

#include "hal.h"

static const char *TAG = "ES8311_DRV";
static const char *AUDIO_NVS_NAMESPACE = "audio";
static const char *AUDIO_NVS_KEY_VOLUME = "volume";

static i2s_chan_handle_t s_tx_handle = nullptr;
static i2s_chan_handle_t s_rx_handle = nullptr;
static es8311_handle_t s_es_handle = nullptr;
static bool s_initialized = false;
static bool s_tx_preloaded = false;
static uint32_t s_preload_bytes = 0;
static uint32_t s_total_write_bytes = 0;
static uint32_t s_total_write_calls = 0;
static uint32_t s_total_write_failures = 0;
static int s_voice_volume = 0;
static bool s_volume_loaded = false;

static bool load_volume_from_nvs(int *out_volume) {
    if (out_volume == nullptr) {
        return false;
    }

    nvs_handle_t handle = 0;
    esp_err_t ret = nvs_open(AUDIO_NVS_NAMESPACE, NVS_READONLY, &handle);
    if (ret != ESP_OK) {
        return false;
    }

    uint8_t value = 0;
    ret = nvs_get_u8(handle, AUDIO_NVS_KEY_VOLUME, &value);
    nvs_close(handle);

    if (ret != ESP_OK) {
        return false;
    }

    *out_volume = (int)value;
    return true;
}

bool audio_codec_driver_init(const AudioCodecConfig *cfg) {
    if (cfg == nullptr) {
        return false;
    }

    if (cfg->mic_gain <= ES8311_MIC_GAIN_MIN ||
        cfg->mic_gain >= ES8311_MIC_GAIN_MAX) {
        ESP_LOGE(TAG, "invalid microphone gain enum value: %d", (int)cfg->mic_gain);
        return false;
    }

    if (cfg->enable_power_amp) {
        gpio_config_t pa_cfg = {};
        pa_cfg.intr_type = GPIO_INTR_DISABLE;
        pa_cfg.mode = GPIO_MODE_OUTPUT;
        pa_cfg.pin_bit_mask = 1ULL << cfg->power_amp_pin;
        pa_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
        pa_cfg.pull_up_en = GPIO_PULLUP_DISABLE;

        if (gpio_config(&pa_cfg) != ESP_OK) {
            ESP_LOGE(TAG, "power amp pin config failed");
            return false;
        }

        if (gpio_set_level(cfg->power_amp_pin, 1) != ESP_OK) {
            ESP_LOGE(TAG, "power amp pin set failed");
            return false;
        }
    }

    if (!hal_i2c_master_init(cfg->i2c_port, cfg->i2c_sda_pin, cfg->i2c_scl_pin, 100000)) {
        ESP_LOGE(TAG, "I2C init failed");
        return false;
    }

    es8311_handle_t es_handle = es8311_create(cfg->i2c_port, cfg->i2c_addr);
    if (es_handle == nullptr) {
        ESP_LOGE(TAG, "es8311 create failed");
        return false;
    }
    s_es_handle = es_handle;

    const int mclk_frequency_hz = static_cast<int>(cfg->sample_rate * static_cast<uint32_t>(cfg->mclk_multiple));
    const int sample_frequency_hz = static_cast<int>(cfg->sample_rate);

    const es8311_clock_config_t es_clk = {
        .mclk_inverted = false,
        .sclk_inverted = false,
        .mclk_from_mclk_pin = true,
        .mclk_frequency = mclk_frequency_hz,
        .sample_frequency = sample_frequency_hz,
    };

    if (es8311_init(es_handle, &es_clk, ES8311_RESOLUTION_16, ES8311_RESOLUTION_16) != ESP_OK) {
        ESP_LOGE(TAG, "es8311 init failed");
        return false;
    }

    ESP_LOGI(TAG,
             "Codec init done: sample_rate=%d mclk=%d i2s_port=%d",
             sample_frequency_hz,
             mclk_frequency_hz,
             (int)cfg->i2s_port);

    if (es8311_sample_frequency_config(es_handle,
                                       mclk_frequency_hz,
                                       sample_frequency_hz) != ESP_OK) {
        ESP_LOGE(TAG, "es8311 sample frequency config failed");
        return false;
    }

    int initial_volume = cfg->voice_volume;
    int nvs_volume = 0;
    if (load_volume_from_nvs(&nvs_volume)) {
        initial_volume = nvs_volume;
    }

    if (es8311_voice_volume_set(es_handle, initial_volume, nullptr) != ESP_OK) {
        ESP_LOGE(TAG, "es8311 set volume failed");
        return false;
    }
    s_voice_volume = initial_volume;
    s_volume_loaded = true;

    if (es8311_voice_mute(es_handle, false) != ESP_OK) {
        ESP_LOGE(TAG, "es8311 unmute failed");
        return false;
    }

    if (es8311_microphone_config(es_handle, false) != ESP_OK) {
        ESP_LOGE(TAG, "es8311 microphone config failed");
        return false;
    }

    if (es8311_microphone_gain_set(es_handle, cfg->mic_gain) != ESP_OK) {
        ESP_LOGE(TAG, "es8311 microphone gain failed");
        return false;
    }

    HalI2sStdGpioConfig i2s_gpio_cfg = {};
    i2s_gpio_cfg.mclk = cfg->i2s_mclk_pin;
    i2s_gpio_cfg.bclk = cfg->i2s_bclk_pin;
    i2s_gpio_cfg.ws = cfg->i2s_ws_pin;
    i2s_gpio_cfg.dout = cfg->i2s_dout_pin;
    i2s_gpio_cfg.din = cfg->i2s_din_pin;

    if (!hal_i2s_std_init(cfg->i2s_port,
                          I2S_ROLE_MASTER,
                          cfg->sample_rate,
                          cfg->mclk_multiple,
                          &i2s_gpio_cfg,
                          &s_tx_handle,
                          &s_rx_handle)) {
        ESP_LOGE(TAG, "I2S std init failed");
        return false;
    }

    s_tx_preloaded = false;
    s_preload_bytes = 0;
    s_total_write_bytes = 0;
    s_total_write_calls = 0;
    s_total_write_failures = 0;
    s_initialized = true;
    return true;
}

bool audio_codec_driver_echo_once(size_t buffer_size, TickType_t timeout_ticks) {
    if (!s_initialized || buffer_size == 0) {
        return false;
    }

    void *mic_data = malloc(buffer_size);
    if (mic_data == nullptr) {
        ESP_LOGE(TAG, "malloc failed for echo buffer");
        return false;
    }

    memset(mic_data, 0, buffer_size);

    size_t bytes_read = 0;
    size_t bytes_write = 0;

    esp_err_t read_ret = i2s_channel_read(s_rx_handle, mic_data, buffer_size, &bytes_read, timeout_ticks);
    if (read_ret != ESP_OK) {
        ESP_LOGE(TAG, "i2s read failed");
        free(mic_data);
        return false;
    }

    esp_err_t write_ret = i2s_channel_write(s_tx_handle, mic_data, buffer_size, &bytes_write, timeout_ticks);
    if (write_ret != ESP_OK) {
        ESP_LOGE(TAG, "i2s write failed");
        free(mic_data);
        return false;
    }

    free(mic_data);
    return bytes_read == bytes_write;
}

bool audio_codec_driver_read_pcm(void *buffer,
                                 size_t buffer_size,
                                 size_t *bytes_read,
                                 TickType_t timeout_ticks) {
    if (!s_initialized || buffer == nullptr || buffer_size == 0 || bytes_read == nullptr) {
        return false;
    }
    *bytes_read = 0;
    const esp_err_t result = i2s_channel_read(
        s_rx_handle, buffer, buffer_size, bytes_read, timeout_ticks);
    if (result != ESP_OK && result != ESP_ERR_TIMEOUT) {
        ESP_LOGE(TAG, "i2s microphone read failed: %s", esp_err_to_name(result));
        return false;
    }
    return *bytes_read > 0;
}

bool audio_codec_driver_preload_pcm(const uint8_t *pcm_data, size_t pcm_size, size_t *bytes_preloaded) {
    if (!s_initialized || pcm_data == nullptr || pcm_size == 0) {
        return false;
    }

    size_t local_preloaded = 0;
    if (i2s_channel_disable(s_tx_handle) != ESP_OK) {
        ESP_LOGE(TAG, "i2s tx disable failed");
        return false;
    }

    if (i2s_channel_preload_data(s_tx_handle, pcm_data, pcm_size, &local_preloaded) != ESP_OK || local_preloaded == 0) {
        ESP_LOGE(TAG, "i2s tx preload failed");
        return false;
    }

    if (i2s_channel_enable(s_tx_handle) != ESP_OK) {
        ESP_LOGE(TAG, "i2s tx enable failed");
        return false;
    }

    s_tx_preloaded = true;
    s_preload_bytes = (uint32_t)local_preloaded;
    if (bytes_preloaded != nullptr) {
        *bytes_preloaded = local_preloaded;
    }
    ESP_LOGI(TAG, "I2S preload ok: %u bytes", (unsigned)s_preload_bytes);

    return true;
}

bool audio_codec_driver_play_pcm(const uint8_t *pcm_data, size_t pcm_size, TickType_t timeout_ticks) {
    if (!s_initialized || pcm_data == nullptr || pcm_size == 0) {
        return false;
    }

    size_t bytes_write = 0;
    esp_err_t write_ret = i2s_channel_write(s_tx_handle, pcm_data, pcm_size, &bytes_write, timeout_ticks);
    if (write_ret != ESP_OK) {
        s_total_write_failures++;
        ESP_LOGE(TAG, "i2s pcm write failed: %s", esp_err_to_name(write_ret));
        return false;
    }

    s_total_write_calls++;
    s_total_write_bytes += (uint32_t)bytes_write;

    return bytes_write == pcm_size;
}

void audio_codec_driver_get_playback_stats(AudioPlaybackStats *out) {
    if (out == nullptr) {
        return;
    }

    out->initialized = s_initialized;
    out->tx_preloaded = s_tx_preloaded;
    out->preload_bytes = s_preload_bytes;
    out->total_write_bytes = s_total_write_bytes;
    out->total_write_calls = s_total_write_calls;
    out->total_write_failures = s_total_write_failures;
}

bool audio_codec_driver_set_volume(int volume) {
    if (!s_initialized || s_es_handle == nullptr) {
        return false;
    }

    if (volume < 0) {
        volume = 0;
    } else if (volume > 100) {
        volume = 100;
    }

    if (es8311_voice_volume_set(s_es_handle, volume, nullptr) != ESP_OK) {
        ESP_LOGE(TAG, "es8311 set volume failed");
        return false;
    }

    s_voice_volume = volume;
    return true;
}

int audio_codec_driver_get_volume(void) {
    if (!s_volume_loaded) {
        int nvs_volume = 0;
        if (load_volume_from_nvs(&nvs_volume)) {
            s_voice_volume = nvs_volume;
        }
        s_volume_loaded = true;
    }

    return s_voice_volume;
}

bool audio_codec_driver_save_volume_to_nvs(int volume) {
    if (volume < 0) {
        volume = 0;
    } else if (volume > 100) {
        volume = 100;
    }

    nvs_handle_t handle = 0;
    esp_err_t ret = nvs_open(AUDIO_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "NVS open for volume write failed: %s", esp_err_to_name(ret));
        return false;
    }

    ret = nvs_set_u8(handle, AUDIO_NVS_KEY_VOLUME, (uint8_t)volume);
    if (ret == ESP_OK) {
        ret = nvs_commit(handle);
    }
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "NVS write volume failed: %s", esp_err_to_name(ret));
        nvs_close(handle);
        return false;
    }

    nvs_close(handle);
    return true;
}
