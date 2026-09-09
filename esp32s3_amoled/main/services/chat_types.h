#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AURA_MAX_UTTERANCE_WORDS 32
#define AURA_CHAT_TEXT_MAX 384
#define AURA_CHAT_REQUEST_ID_MAX 40
#define AURA_CHAT_ASSISTANT_MAX_CHARS 1200

typedef struct {
    uint8_t id;
    float confidence;
    int64_t timestamp_ms;
    char label[20];
} AiUtteranceWord;

typedef struct {
    size_t word_count;
    AiUtteranceWord words[AURA_MAX_UTTERANCE_WORDS];
    int64_t completed_at_ms;
} AiUtterance;

typedef enum {
    CHAT_UI_READY,
    CHAT_UI_SIGNING,
    CHAT_UI_FINISHING,
    CHAT_UI_SENDING,
    CHAT_UI_THINKING,
    CHAT_UI_STREAMING,
    CHAT_UI_RECORDING,
    CHAT_UI_UPLOADING,
    CHAT_UI_TRANSCRIBING,
    CHAT_UI_ANIMATING,
    CHAT_UI_OFFLINE,
    CHAT_UI_ERROR
} ChatUiState;

typedef enum {
    CHAT_UI_EVENT_STATE,
    CHAT_UI_EVENT_COMPOSER,
    CHAT_UI_EVENT_ENDPOINT_PROGRESS,
    CHAT_UI_EVENT_USER_MESSAGE,
    CHAT_UI_EVENT_ASSISTANT_START,
    CHAT_UI_EVENT_ASSISTANT_DELTA,
    CHAT_UI_EVENT_ASSISTANT_DONE,
    CHAT_UI_EVENT_ERROR,
    CHAT_UI_EVENT_WIFI,
    CHAT_UI_EVENT_PLAY_ANIMATION,
    CHAT_UI_EVENT_PLAY_SD_ANIMATION,
    CHAT_UI_EVENT_PLAY_SD_SKELETAL_ANIMATION,
    CHAT_UI_EVENT_SPEECH_TRANSCRIPT,
    CHAT_UI_EVENT_SPEECH_DISPLAY,
    CHAT_UI_EVENT_SPEECH_LEVEL,
    CHAT_UI_EVENT_CLEAR
} ChatUiEventType;

typedef struct {
    ChatUiEventType type;
    ChatUiState state;
    uint8_t progress_percent;
    bool shortened;
    char request_id[AURA_CHAT_REQUEST_ID_MAX];
    char text[AURA_CHAT_TEXT_MAX];
} ChatUiEvent;

#ifdef __cplusplus
}
#endif
