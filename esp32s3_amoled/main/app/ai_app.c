#include "ai_app.h"

#include <stdio.h>
#include <string.h>

#include "services_chat.h"
#include "services_radio_mode.h"
#include "services_speech.h"
#include "services_utterance.h"
#include "sign_animation_player.h"

#define AI_CHAT_MAX_MESSAGES 8
#define AI_CHAT_ASSISTANT_MAX_CHARS 1200

typedef struct {
    lv_obj_t *row;
    lv_obj_t *label;
    bool assistant;
} MessageView;

static lv_obj_t *s_home_screen = NULL;
static lv_obj_t *s_ai_screen = NULL;
static lv_obj_t *s_ai_icon = NULL;
static lv_obj_t *s_title_label = NULL;
static lv_obj_t *s_message_list = NULL;
static lv_obj_t *s_composer = NULL;
static lv_obj_t *s_listen_panel = NULL;
static lv_obj_t *s_sign_tab = NULL;
static lv_obj_t *s_listen_tab = NULL;
static lv_obj_t *s_assist_tab = NULL;
static lv_obj_t *s_record_button = NULL;
static lv_obj_t *s_record_button_label = NULL;
static lv_obj_t *s_listen_transcript_label = NULL;
static lv_obj_t *s_listen_display_label = NULL;
static lv_obj_t *s_listen_level_bar = NULL;
static lv_obj_t *s_chip_row = NULL;
static lv_obj_t *s_progress_bar = NULL;
static lv_obj_t *s_state_label = NULL;
static lv_obj_t *s_wifi_label = NULL;
static lv_obj_t *s_stop_retry_label = NULL;
static lv_obj_t *s_setup_modal = NULL;
static lv_obj_t *s_thinking_label = NULL;
static lv_timer_t *s_thinking_timer = NULL;
static MessageView s_messages[AI_CHAT_MAX_MESSAGES] = {};
static size_t s_message_count = 0;
static char s_assistant_text[AI_CHAT_ASSISTANT_MAX_CHARS + 1] = {};
static uint8_t s_thinking_step = 0;
static bool s_open_transitioning = false;
static lv_timer_t *s_open_timer = NULL;

typedef enum {
    CONVERSATION_MODE_SIGN,
    CONVERSATION_MODE_LISTEN,
    CONVERSATION_MODE_ASSISTANT
} ConversationMode;

static ConversationMode s_conversation_mode = CONVERSATION_MODE_SIGN;

static lv_color_t color_hex(uint32_t hex)
{
    return lv_color_hex(hex);
}

static void style_plain_container(lv_obj_t *obj)
{
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
}

static void message_opa_anim_cb(void *object, int32_t value)
{
    lv_obj_set_style_opa((lv_obj_t *)object, (lv_opa_t)value, LV_PART_MAIN);
}

static void message_translate_anim_cb(void *object, int32_t value)
{
    lv_obj_set_style_translate_y((lv_obj_t *)object, (lv_coord_t)value, LV_PART_MAIN);
}

static void message_zoom_anim_cb(void *object, int32_t value)
{
    lv_obj_set_style_transform_zoom((lv_obj_t *)object, (lv_coord_t)value, LV_PART_MAIN);
}

static void animate_message_entrance(lv_obj_t *row, lv_obj_t *bubble)
{
    if (row == NULL || bubble == NULL) {
        return;
    }

    lv_obj_set_style_opa(row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_translate_y(row, 8, LV_PART_MAIN);
    lv_obj_set_style_transform_zoom(bubble, 246, LV_PART_MAIN);

    lv_anim_t opacity;
    lv_anim_init(&opacity);
    lv_anim_set_var(&opacity, row);
    lv_anim_set_exec_cb(&opacity, message_opa_anim_cb);
    lv_anim_set_values(&opacity, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_time(&opacity, 180);
    lv_anim_set_path_cb(&opacity, lv_anim_path_ease_out);
    lv_anim_start(&opacity);

    lv_anim_t translate;
    lv_anim_init(&translate);
    lv_anim_set_var(&translate, row);
    lv_anim_set_exec_cb(&translate, message_translate_anim_cb);
    lv_anim_set_values(&translate, 8, 0);
    lv_anim_set_time(&translate, 220);
    lv_anim_set_path_cb(&translate, lv_anim_path_ease_out);
    lv_anim_start(&translate);

    lv_anim_t zoom;
    lv_anim_init(&zoom);
    lv_anim_set_var(&zoom, bubble);
    lv_anim_set_exec_cb(&zoom, message_zoom_anim_cb);
    lv_anim_set_values(&zoom, 246, 256);
    lv_anim_set_time(&zoom, 240);
    lv_anim_set_path_cb(&zoom, lv_anim_path_overshoot);
    lv_anim_start(&zoom);
}

static const char *state_text(ChatUiState state)
{
    switch (state) {
        case CHAT_UI_READY: return "Ready";
        case CHAT_UI_SIGNING: return "Signing";
        case CHAT_UI_FINISHING: return "Finishing...";
        case CHAT_UI_SENDING: return "Sending";
        case CHAT_UI_THINKING: return "Thinking";
        case CHAT_UI_STREAMING: return "Streaming";
        case CHAT_UI_RECORDING: return "Listening";
        case CHAT_UI_UPLOADING: return "Sending audio";
        case CHAT_UI_TRANSCRIBING: return "Transcribing";
        case CHAT_UI_ANIMATING: return "Animating";
        case CHAT_UI_OFFLINE: return "Offline";
        case CHAT_UI_ERROR: return "Error";
        default: return "Ready";
    }
}

static void set_state(ChatUiState state)
{
    if (s_state_label != NULL) {
        lv_label_set_text(s_state_label, state_text(state));
        lv_obj_set_style_text_color(s_state_label,
                                    state == CHAT_UI_ERROR || state == CHAT_UI_OFFLINE
                                        ? color_hex(0xff7b72)
                                        : color_hex(0x8b949e),
                                    LV_PART_MAIN);
    }
    if (s_stop_retry_label != NULL) {
        const bool generating = state == CHAT_UI_SENDING ||
                                state == CHAT_UI_THINKING ||
                                state == CHAT_UI_STREAMING;
        lv_label_set_text(s_stop_retry_label, generating ? "Stop" : "Retry");
    }
    if (s_record_button_label != NULL) {
        lv_label_set_text(s_record_button_label,
                          state == CHAT_UI_RECORDING ? "Release to send" : "Hold to listen");
    }
    if (s_record_button != NULL) {
        lv_obj_set_style_bg_color(s_record_button,
                                  state == CHAT_UI_RECORDING
                                      ? color_hex(0xda3633)
                                      : color_hex(0x238636),
                                  LV_PART_MAIN);
    }
}

static void set_animation_message(const char *message)
{
    if (s_listen_display_label != NULL && message != NULL) {
        lv_label_set_text(s_listen_display_label, message);
    }
}

static void animation_finished_cb(SignAnimationPlaybackResult result, void *user_data)
{
    (void)user_data;
    set_state(CHAT_UI_READY);
    if (s_conversation_mode != CONVERSATION_MODE_LISTEN) {
        return;
    }
    switch (result) {
        case SIGN_ANIMATION_PLAYBACK_COMPLETED_WITH_SKIPS:
            set_animation_message("Some matching animations were unavailable.");
            break;
        case SIGN_ANIMATION_PLAYBACK_NO_PLAYABLE_ASSETS:
            set_animation_message(
                "Matching animation files are missing or unreadable on the SD card.");
            break;
        case SIGN_ANIMATION_PLAYBACK_COMPLETED:
        default:
            break;
    }
}

static void report_animation_start_failure(SignAnimationPlayResult result)
{
    set_state(CHAT_UI_READY);
    switch (result) {
        case SIGN_ANIMATION_PLAY_NO_MATCH:
            set_animation_message("No animation matches the recognized words.");
            break;
        case SIGN_ANIMATION_PLAY_PIPELINE_UNAVAILABLE:
        case SIGN_ANIMATION_PLAY_PLAYER_UNAVAILABLE:
            set_animation_message("Animation player is unavailable. Please try again.");
            break;
        case SIGN_ANIMATION_PLAY_STARTED:
        default:
            break;
    }
}

static void stop_thinking(void)
{
    if (s_thinking_timer != NULL) {
        lv_timer_del(s_thinking_timer);
        s_thinking_timer = NULL;
    }
    s_thinking_label = NULL;
    s_thinking_step = 0;
}

static void thinking_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (s_thinking_label == NULL) {
        stop_thinking();
        return;
    }
    static const char *frames[] = {".", "..", "..."};
    lv_label_set_text(s_thinking_label, frames[s_thinking_step % 3]);
    ++s_thinking_step;
}

static void remove_oldest_message(void)
{
    if (s_message_count < AI_CHAT_MAX_MESSAGES) {
        return;
    }
    if (s_messages[0].label == s_thinking_label) {
        stop_thinking();
    }
    lv_obj_del(s_messages[0].row);
    memmove(&s_messages[0],
            &s_messages[1],
            (AI_CHAT_MAX_MESSAGES - 1) * sizeof(s_messages[0]));
    --s_message_count;
}

static lv_obj_t *add_message(bool assistant, const char *text)
{
    if (s_message_list == NULL) {
        return NULL;
    }

    remove_oldest_message();
    const bool follow_bottom = lv_obj_get_scroll_bottom(s_message_list) < 24;

    lv_obj_t *row = lv_obj_create(s_message_list);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, LV_SIZE_CONTENT);
    style_plain_container(row);
    lv_obj_set_style_pad_top(row, 3, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(row, 3, LV_PART_MAIN);

    lv_obj_t *bubble = lv_obj_create(row);
    lv_obj_set_width(bubble, assistant ? LV_PCT(100) : 286);
    lv_obj_set_height(bubble, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(bubble, 14, LV_PART_MAIN);
    lv_obj_set_style_border_width(bubble, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(bubble, 10, LV_PART_MAIN);
    lv_obj_set_style_bg_color(bubble,
                              assistant ? color_hex(0x161b22) : color_hex(0x1f6feb),
                              LV_PART_MAIN);
    lv_obj_set_style_bg_opa(bubble, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_clear_flag(bubble, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(bubble, assistant ? LV_ALIGN_TOP_LEFT : LV_ALIGN_TOP_RIGHT, 0, 0);

    lv_obj_t *label = lv_label_create(bubble);
    lv_obj_set_width(label, assistant ? 318 : 266);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    lv_label_set_text(label, text != NULL ? text : "");
    lv_obj_set_style_text_color(label, color_hex(0xf0f6fc), LV_PART_MAIN);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_18, LV_PART_MAIN);

    s_messages[s_message_count].row = row;
    s_messages[s_message_count].label = label;
    s_messages[s_message_count].assistant = assistant;
    ++s_message_count;

    lv_obj_update_layout(s_message_list);
    animate_message_entrance(row, bubble);
    if (follow_bottom) {
        lv_obj_scroll_to_view(row, LV_ANIM_ON);
    }
    return label;
}

static void clear_messages(bool show_welcome)
{
    stop_thinking();
    for (size_t i = 0; i < s_message_count; ++i) {
        if (s_messages[i].row != NULL) {
            lv_obj_del(s_messages[i].row);
        }
    }
    memset(s_messages, 0, sizeof(s_messages));
    s_message_count = 0;
    s_assistant_text[0] = '\0';
    if (show_welcome) {
        add_message(true, "Sign a message. Pause for one second when finished.");
    }
}

static void render_chips(const char *encoded_words)
{
    if (s_chip_row == NULL) {
        return;
    }
    lv_obj_clean(s_chip_row);

    if (encoded_words == NULL || encoded_words[0] == '\0') {
        lv_obj_t *hint = lv_label_create(s_chip_row);
        lv_label_set_text(hint, "Sign a prompt...");
        lv_obj_set_style_text_color(hint, color_hex(0x8b949e), LV_PART_MAIN);
        lv_obj_set_style_text_font(hint, &lv_font_montserrat_16, LV_PART_MAIN);
        return;
    }

    char words[AURA_CHAT_TEXT_MAX] = {};
    strlcpy(words, encoded_words, sizeof(words));
    char *save = NULL;
    char *word = strtok_r(words, "\n", &save);
    while (word != NULL) {
        lv_obj_t *chip = lv_obj_create(s_chip_row);
        lv_obj_set_height(chip, 27);
        lv_obj_set_width(chip, LV_SIZE_CONTENT);
        lv_obj_set_style_radius(chip, 14, LV_PART_MAIN);
        lv_obj_set_style_border_width(chip, 0, LV_PART_MAIN);
        lv_obj_set_style_bg_color(chip, color_hex(0x21262d), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(chip, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_pad_left(chip, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_right(chip, 10, LV_PART_MAIN);
        lv_obj_set_style_pad_top(chip, 4, LV_PART_MAIN);
        lv_obj_set_style_pad_bottom(chip, 4, LV_PART_MAIN);
        lv_obj_clear_flag(chip, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *label = lv_label_create(chip);
        lv_label_set_text(label, word);
        lv_obj_set_style_text_color(label, color_hex(0xf0f6fc), LV_PART_MAIN);
        lv_obj_set_style_text_font(label, &lv_font_montserrat_14, LV_PART_MAIN);
        word = strtok_r(NULL, "\n", &save);
    }
    lv_obj_scroll_to_x(s_chip_row, LV_COORD_MAX, LV_ANIM_ON);
}

static void hide_setup_modal(void)
{
    if (s_setup_modal != NULL) {
        lv_obj_del(s_setup_modal);
        s_setup_modal = NULL;
    }
}

static void show_setup_modal(const char *setup_text)
{
    char ssid[33] = {};
    char password[65] = {};
    bool open_network = false;
    if (setup_text == NULL ||
        sscanf(setup_text, "Setup %32s / %64s / 192.168.4.1", ssid, password) != 2) {
        return;
    }
    open_network = strcmp(password, "open") == 0;
    hide_setup_modal();
    s_setup_modal = lv_obj_create(s_ai_screen);
    lv_obj_set_pos(s_setup_modal, 18, 52);
    lv_obj_set_size(s_setup_modal, 332, 300);
    lv_obj_set_style_bg_color(s_setup_modal, color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_setup_modal, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_setup_modal, color_hex(0x58a6ff), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_setup_modal, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(s_setup_modal, 16, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_setup_modal, 10, LV_PART_MAIN);
    lv_obj_clear_flag(s_setup_modal, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(s_setup_modal);
    lv_label_set_text(title, "Connect AURA to Wi-Fi");
    lv_obj_set_style_text_color(title, color_hex(0xf0f6fc), LV_PART_MAIN);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_18, LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 0);

#if LV_USE_QRCODE
    char qr_payload[160] = {};
    if (open_network) {
        snprintf(qr_payload, sizeof(qr_payload), "WIFI:T:nopass;S:%s;;", ssid);
    } else {
        snprintf(qr_payload,
                 sizeof(qr_payload),
                 "WIFI:T:WPA;S:%s;P:%s;;",
                 ssid,
                 password);
    }
    lv_obj_t *qr = lv_qrcode_create(s_setup_modal,
                                    154,
                                    color_hex(0x0d1117),
                                    color_hex(0xf0f6fc));
    lv_qrcode_update(qr, qr_payload, strlen(qr_payload));
    lv_obj_align(qr, LV_ALIGN_TOP_MID, 0, 32);
#endif

    lv_obj_t *details = lv_label_create(s_setup_modal);
    if (open_network) {
        lv_label_set_text_fmt(details,
                              "Network: %s\nNo password required\nThen open 192.168.4.1",
                              ssid);
    } else {
        lv_label_set_text_fmt(details,
                              "Network: %s\nPassword: %s\nThen open 192.168.4.1",
                              ssid,
                              password);
    }
    lv_obj_set_width(details, 300);
    lv_label_set_long_mode(details, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(details, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_color(details, color_hex(0xc9d1d9), LV_PART_MAIN);
    lv_obj_set_style_text_font(details, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(details, LV_ALIGN_BOTTOM_MID, 0, -2);
    lv_obj_move_foreground(s_setup_modal);
}

static void back_event_cb(lv_event_t *event)
{
    (void)event;
    ai_app_request_close();
}

static void undo_event_cb(lv_event_t *event)
{
    (void)event;
    utterance_service_undo();
}

static void clear_event_cb(lv_event_t *event)
{
    (void)event;
    sign_animation_player_stop();
    speech_service_cancel();
    chat_service_cancel();
    chat_service_clear_history();
    utterance_service_clear();
    clear_messages(true);
    if (s_listen_transcript_label != NULL) {
        lv_label_set_text(s_listen_transcript_label, "Hold the button while the other person speaks.");
    }
    if (s_listen_display_label != NULL) {
        lv_label_set_text(s_listen_display_label, "The transcript and supported signs will appear here.");
    }
    if (s_listen_level_bar != NULL) {
        lv_bar_set_value(s_listen_level_bar, 0, LV_ANIM_OFF);
    }
    set_state(CHAT_UI_READY);
}

static void send_event_cb(lv_event_t *event)
{
    (void)event;
    utterance_service_submit_now();
}

static void stop_retry_event_cb(lv_event_t *event)
{
    (void)event;
    if (chat_service_is_busy()) {
        chat_service_cancel();
    } else {
        chat_service_retry_last();
    }
}

static lv_obj_t *create_text_button(lv_obj_t *parent,
                                    const char *text,
                                    lv_event_cb_t callback,
                                    int16_t width)
{
    lv_obj_t *button = lv_btn_create(parent);
    lv_obj_set_size(button, width, 34);
    lv_obj_set_style_radius(button, 9, LV_PART_MAIN);
    lv_obj_set_style_bg_color(button, color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(button, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_center(label);
    return label;
}

static void style_mode_tab(lv_obj_t *button, bool active)
{
    if (button == NULL) {
        return;
    }
    lv_obj_set_style_bg_color(button,
                              active ? color_hex(0x1f6feb) : color_hex(0x21262d),
                              LV_PART_MAIN);
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, LV_PART_MAIN);
}

static void set_conversation_mode(ConversationMode mode)
{
    s_conversation_mode = mode;
    sign_animation_player_stop();
    style_mode_tab(s_sign_tab, mode == CONVERSATION_MODE_SIGN);
    style_mode_tab(s_listen_tab, mode == CONVERSATION_MODE_LISTEN);
    style_mode_tab(s_assist_tab, mode == CONVERSATION_MODE_ASSISTANT);
    if (s_title_label != NULL) {
        lv_label_set_text(s_title_label,
                          mode == CONVERSATION_MODE_ASSISTANT
                              ? "AI Assist"
                              : "Conversation");
    }
    if (mode == CONVERSATION_MODE_SIGN) {
        speech_service_cancel();
        radio_mode_leave_chat();
        chat_service_set_mode(CHAT_SERVICE_DIRECT_COMMUNICATION);
        utterance_service_set_enabled(true);
        if (s_message_list != NULL) {
            lv_obj_clear_flag(s_message_list, LV_OBJ_FLAG_HIDDEN);
        }
        if (s_composer != NULL) {
            lv_obj_clear_flag(s_composer, LV_OBJ_FLAG_HIDDEN);
        }
        if (s_listen_panel != NULL) {
            lv_obj_add_flag(s_listen_panel, LV_OBJ_FLAG_HIDDEN);
        }
        if (s_wifi_label != NULL) {
            lv_label_set_text(s_wifi_label, "Local");
            lv_obj_set_style_text_color(s_wifi_label, color_hex(0x3fb950), LV_PART_MAIN);
        }
    } else if (mode == CONVERSATION_MODE_LISTEN) {
        chat_service_cancel();
        radio_mode_enter_chat();
        utterance_service_set_enabled(false);
        if (s_message_list != NULL) {
            lv_obj_add_flag(s_message_list, LV_OBJ_FLAG_HIDDEN);
        }
        if (s_composer != NULL) {
            lv_obj_add_flag(s_composer, LV_OBJ_FLAG_HIDDEN);
        }
        if (s_listen_panel != NULL) {
            lv_obj_clear_flag(s_listen_panel, LV_OBJ_FLAG_HIDDEN);
        }
        if (s_wifi_label != NULL) {
            lv_label_set_text(s_wifi_label, "Wi-Fi...");
            lv_obj_set_style_text_color(s_wifi_label, color_hex(0x8b949e), LV_PART_MAIN);
        }
    } else {
        speech_service_cancel();
        radio_mode_enter_chat();
        chat_service_set_mode(CHAT_SERVICE_ASSISTANT);
        utterance_service_set_enabled(true);
        if (s_message_list != NULL) {
            lv_obj_clear_flag(s_message_list, LV_OBJ_FLAG_HIDDEN);
        }
        if (s_composer != NULL) {
            lv_obj_clear_flag(s_composer, LV_OBJ_FLAG_HIDDEN);
        }
        if (s_listen_panel != NULL) {
            lv_obj_add_flag(s_listen_panel, LV_OBJ_FLAG_HIDDEN);
        }
        if (s_wifi_label != NULL) {
            lv_label_set_text(s_wifi_label, "Wi-Fi...");
            lv_obj_set_style_text_color(s_wifi_label, color_hex(0x8b949e), LV_PART_MAIN);
        }
    }
    set_state(CHAT_UI_READY);
}

static void sign_tab_event_cb(lv_event_t *event)
{
    (void)event;
    set_conversation_mode(CONVERSATION_MODE_SIGN);
}

static void listen_tab_event_cb(lv_event_t *event)
{
    (void)event;
    set_conversation_mode(CONVERSATION_MODE_LISTEN);
}

static void assist_tab_event_cb(lv_event_t *event)
{
    (void)event;
    set_conversation_mode(CONVERSATION_MODE_ASSISTANT);
}

static void record_button_event_cb(lv_event_t *event)
{
    const lv_event_code_t code = lv_event_get_code(event);
    if (code == LV_EVENT_PRESSED) {
        const SpeechRecordingResult result = speech_service_begin_recording();
        if (result != SPEECH_RECORDING_STARTED) {
            set_state(CHAT_UI_ERROR);
            if (s_listen_display_label != NULL) {
                const char *message = result == SPEECH_RECORDING_UNAVAILABLE
                                          ? "Microphone service unavailable. Restart device."
                                          : result == SPEECH_RECORDING_QUEUE_FULL
                                                ? "Microphone command queue is full. Try again."
                                                : "Microphone is busy. Try again in a moment.";
                lv_label_set_text(s_listen_display_label, message);
            }
        }
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        speech_service_finish_recording();
    }
}

static void open_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    s_open_timer = NULL;
    s_open_transitioning = false;
    lv_obj_set_style_transform_zoom(s_ai_icon, 256, LV_PART_MAIN);
    set_conversation_mode(CONVERSATION_MODE_SIGN);
    lv_scr_load(s_ai_screen);
}

static void open_event_cb(lv_event_t *event)
{
    (void)event;
    if (s_open_transitioning || s_ai_screen == NULL) {
        return;
    }
    s_open_transitioning = true;
    lv_obj_set_style_transform_zoom(s_ai_icon, 286, LV_PART_MAIN);
    s_open_timer = lv_timer_create(open_timer_cb, 70, NULL);
    lv_timer_set_repeat_count(s_open_timer, 1);
}

bool ai_app_create(lv_obj_t *home_screen, lv_obj_t *ai_screen, const AiAppConfig *cfg)
{
    if (home_screen == NULL || ai_screen == NULL || cfg == NULL) {
        return false;
    }
    s_home_screen = home_screen;
    s_ai_screen = ai_screen;

    s_ai_icon = lv_obj_create(s_home_screen);
    lv_obj_set_size(s_ai_icon, 168, 72);
    lv_obj_align(s_ai_icon, LV_ALIGN_TOP_RIGHT, -12, 150);
    lv_obj_set_style_bg_color(s_ai_icon, color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_ai_icon, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_ai_icon, color_hex(0x58a6ff), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_ai_icon, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(s_ai_icon, 10, LV_PART_MAIN);
    lv_obj_set_style_transform_zoom(s_ai_icon, 256, LV_PART_MAIN);
    lv_obj_add_flag(s_ai_icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_ai_icon, open_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *icon_title = lv_label_create(s_ai_icon);
    lv_label_set_text(icon_title, "Conversation\nSign + speech");
    lv_obj_set_style_text_color(icon_title, color_hex(0xf0f6fc), LV_PART_MAIN);
    lv_obj_set_style_text_align(icon_title, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_center(icon_title);

    lv_obj_set_style_bg_color(s_ai_screen, color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_ai_screen, LV_OPA_COVER, LV_PART_MAIN);

    lv_obj_t *header = lv_obj_create(s_ai_screen);
    lv_obj_set_pos(header, 0, 0);
    lv_obj_set_size(header, cfg->screen_w, 40);
    lv_obj_set_style_bg_color(header, color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(header, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(header, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(header, 0, LV_PART_MAIN);
    lv_obj_clear_flag(header, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *back = lv_btn_create(header);
    lv_obj_set_pos(back, 4, 3);
    lv_obj_set_size(back, 36, 34);
    lv_obj_set_style_bg_opa(back, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(back, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(back, back_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_label = lv_label_create(back);
    lv_label_set_text(back_label, LV_SYMBOL_LEFT);
    lv_obj_center(back_label);

    s_title_label = lv_label_create(header);
    lv_label_set_text(s_title_label, "Conversation");
    lv_obj_set_style_text_color(s_title_label, color_hex(0xf0f6fc), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_title_label, &lv_font_montserrat_18, LV_PART_MAIN);
    lv_obj_align(s_title_label, LV_ALIGN_TOP_LEFT, 44, 2);

    s_state_label = lv_label_create(header);
    lv_label_set_text(s_state_label, "Ready");
    lv_obj_set_style_text_color(s_state_label, color_hex(0x8b949e), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_state_label, &lv_font_montserrat_10, LV_PART_MAIN);
    lv_obj_align(s_state_label, LV_ALIGN_BOTTOM_LEFT, 45, -2);

    s_wifi_label = lv_label_create(header);
    lv_label_set_text(s_wifi_label, "Wi-Fi --");
    lv_obj_set_style_text_color(s_wifi_label, color_hex(0x8b949e), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_wifi_label, &lv_font_montserrat_10, LV_PART_MAIN);
    lv_obj_align(s_wifi_label, LV_ALIGN_LEFT_MID, 218, 0);

    lv_obj_t *header_clear = lv_btn_create(header);
    lv_obj_set_size(header_clear, 54, 30);
    lv_obj_align(header_clear, LV_ALIGN_RIGHT_MID, -4, 0);
    lv_obj_set_style_bg_opa(header_clear, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(header_clear, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(header_clear, clear_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *header_clear_label = lv_label_create(header_clear);
    lv_label_set_text(header_clear_label, "Clear");
    lv_obj_set_style_text_color(header_clear_label, color_hex(0x8b949e), LV_PART_MAIN);
    lv_obj_set_style_text_font(header_clear_label, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_center(header_clear_label);

    lv_obj_t *mode_bar = lv_obj_create(s_ai_screen);
    lv_obj_set_pos(mode_bar, 8, 43);
    lv_obj_set_size(mode_bar, cfg->screen_w - 16, 36);
    style_plain_container(mode_bar);
    lv_obj_set_flex_flow(mode_bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(mode_bar, 6, LV_PART_MAIN);
    s_sign_tab = lv_btn_create(mode_bar);
    lv_obj_set_size(s_sign_tab, 112, 34);
    lv_obj_set_style_radius(s_sign_tab, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_sign_tab, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(s_sign_tab, sign_tab_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *sign_tab_label = lv_label_create(s_sign_tab);
    lv_label_set_text(sign_tab_label, "I Sign");
    lv_obj_set_style_text_font(sign_tab_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_center(sign_tab_label);
    s_listen_tab = lv_btn_create(mode_bar);
    lv_obj_set_size(s_listen_tab, 112, 34);
    lv_obj_set_style_radius(s_listen_tab, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_listen_tab, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(s_listen_tab, listen_tab_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *listen_tab_label = lv_label_create(s_listen_tab);
    lv_label_set_text(listen_tab_label, "Listen");
    lv_obj_set_style_text_font(listen_tab_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_center(listen_tab_label);
    s_assist_tab = lv_btn_create(mode_bar);
    lv_obj_set_size(s_assist_tab, 112, 34);
    lv_obj_set_style_radius(s_assist_tab, 10, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_assist_tab, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(s_assist_tab, assist_tab_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *assist_tab_label = lv_label_create(s_assist_tab);
    lv_label_set_text(assist_tab_label, "AI Chat");
    lv_obj_set_style_text_font(assist_tab_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_center(assist_tab_label);

    s_message_list = lv_obj_create(s_ai_screen);
    lv_obj_set_pos(s_message_list, 8, 82);
    lv_obj_set_size(s_message_list, cfg->screen_w - 16, 286);
    lv_obj_set_style_bg_opa(s_message_list, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_message_list, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_message_list, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_row(s_message_list, 2, LV_PART_MAIN);
    lv_obj_set_scroll_dir(s_message_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_message_list, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_set_flex_flow(s_message_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_message_list,
                          LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);

    s_composer = lv_obj_create(s_ai_screen);
    lv_obj_set_pos(s_composer, 0, 368);
    lv_obj_set_size(s_composer, cfg->screen_w, 80);
    lv_obj_set_style_bg_color(s_composer, color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_composer, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_composer, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_composer, 0, LV_PART_MAIN);
    lv_obj_clear_flag(s_composer, LV_OBJ_FLAG_SCROLLABLE);

    s_chip_row = lv_obj_create(s_composer);
    lv_obj_set_pos(s_chip_row, 8, 3);
    lv_obj_set_size(s_chip_row, cfg->screen_w - 16, 30);
    lv_obj_set_style_bg_opa(s_chip_row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_chip_row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_chip_row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_column(s_chip_row, 5, LV_PART_MAIN);
    lv_obj_set_scroll_dir(s_chip_row, LV_DIR_HOR);
    lv_obj_set_scrollbar_mode(s_chip_row, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(s_chip_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_chip_row,
                          LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    render_chips("");

    s_progress_bar = lv_bar_create(s_composer);
    lv_obj_set_pos(s_progress_bar, 8, 34);
    lv_obj_set_size(s_progress_bar, cfg->screen_w - 16, 3);
    lv_bar_set_range(s_progress_bar, 0, 100);
    lv_bar_set_value(s_progress_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_progress_bar, color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_progress_bar, color_hex(0x58a6ff), LV_PART_INDICATOR);

    lv_obj_t *button_row = lv_obj_create(s_composer);
    lv_obj_set_pos(button_row, 6, 41);
    lv_obj_set_size(button_row, cfg->screen_w - 12, 36);
    style_plain_container(button_row);
    lv_obj_set_flex_flow(button_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(button_row,
                          LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    create_text_button(button_row, "Undo", undo_event_cb, 78);
    create_text_button(button_row, "Clear", clear_event_cb, 78);
    create_text_button(button_row, "Send", send_event_cb, 78);
    s_stop_retry_label = create_text_button(button_row, "Retry", stop_retry_event_cb, 78);

    s_listen_panel = lv_obj_create(s_ai_screen);
    lv_obj_set_pos(s_listen_panel, 8, 82);
    lv_obj_set_size(s_listen_panel, cfg->screen_w - 16, 366);
    lv_obj_set_style_bg_opa(s_listen_panel, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_listen_panel, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_listen_panel, 8, LV_PART_MAIN);
    lv_obj_clear_flag(s_listen_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *listen_title = lv_label_create(s_listen_panel);
    lv_label_set_text(listen_title, "Understand the other person");
    lv_obj_set_style_text_color(listen_title, color_hex(0xf0f6fc), LV_PART_MAIN);
    lv_obj_set_style_text_font(listen_title, &lv_font_montserrat_18, LV_PART_MAIN);
    lv_obj_align(listen_title, LV_ALIGN_TOP_MID, 0, 4);

    s_listen_transcript_label = lv_label_create(s_listen_panel);
    lv_obj_set_width(s_listen_transcript_label, cfg->screen_w - 48);
    lv_label_set_long_mode(s_listen_transcript_label, LV_LABEL_LONG_WRAP);
    lv_label_set_text(s_listen_transcript_label,
                      "Hold the button while the other person speaks.");
    lv_obj_set_style_text_color(s_listen_transcript_label, color_hex(0xf0f6fc), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_listen_transcript_label, &lv_font_montserrat_18, LV_PART_MAIN);
    lv_obj_set_style_text_align(s_listen_transcript_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(s_listen_transcript_label, LV_ALIGN_TOP_MID, 0, 48);

    s_listen_display_label = lv_label_create(s_listen_panel);
    lv_obj_set_width(s_listen_display_label, cfg->screen_w - 48);
    lv_label_set_long_mode(s_listen_display_label, LV_LABEL_LONG_WRAP);
    lv_label_set_text(s_listen_display_label,
                      "The transcript and supported signs will appear here.");
    lv_obj_set_style_text_color(s_listen_display_label, color_hex(0x8b949e), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_listen_display_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_align(s_listen_display_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(s_listen_display_label, LV_ALIGN_TOP_MID, 0, 150);

    s_listen_level_bar = lv_bar_create(s_listen_panel);
    lv_obj_set_size(s_listen_level_bar, cfg->screen_w - 72, 8);
    lv_obj_align(s_listen_level_bar, LV_ALIGN_BOTTOM_MID, 0, -92);
    lv_bar_set_range(s_listen_level_bar, 0, 100);
    lv_bar_set_value(s_listen_level_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_listen_level_bar, color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_listen_level_bar, color_hex(0x3fb950), LV_PART_INDICATOR);

    s_record_button = lv_btn_create(s_listen_panel);
    lv_obj_set_size(s_record_button, cfg->screen_w - 72, 66);
    lv_obj_align(s_record_button, LV_ALIGN_BOTTOM_MID, 0, -12);
    lv_obj_set_style_radius(s_record_button, 18, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(s_record_button, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(s_record_button, record_button_event_cb, LV_EVENT_ALL, NULL);
    s_record_button_label = lv_label_create(s_record_button);
    lv_label_set_text(s_record_button_label, "Hold to listen");
    lv_obj_set_style_text_font(s_record_button_label, &lv_font_montserrat_18, LV_PART_MAIN);
    lv_obj_center(s_record_button_label);
    lv_obj_add_flag(s_listen_panel, LV_OBJ_FLAG_HIDDEN);

    if (!sign_animation_player_create(s_ai_screen,
                                      8,
                                      82,
                                      cfg->screen_w - 16,
                                      cfg->screen_h - 82)) {
        return false;
    }
    sign_animation_player_set_finished_callback(animation_finished_cb, NULL);
    clear_messages(true);
    set_conversation_mode(CONVERSATION_MODE_SIGN);
    return true;
}

lv_obj_t *ai_app_get_screen(void)
{
    return s_ai_screen;
}

void ai_app_request_close(void)
{
    if (s_open_timer != NULL) {
        lv_timer_del(s_open_timer);
        s_open_timer = NULL;
    }
    s_open_transitioning = false;
    sign_animation_player_stop();
    speech_service_cancel();
    utterance_service_set_enabled(false);
    chat_service_cancel();
    radio_mode_leave_chat();
    if (s_home_screen != NULL) {
        lv_scr_load(s_home_screen);
    }
}

void ai_app_set_inference_log(int sample_id,
                              int predicted_label,
                              int actual_label,
                              int64_t infer_us)
{
    (void)sample_id;
    (void)predicted_label;
    (void)actual_label;
    (void)infer_us;
}

void ai_app_handle_chat_event(const ChatUiEvent *event)
{
    if (event == NULL) {
        return;
    }
    if (event->type != CHAT_UI_EVENT_WIFI ||
        s_conversation_mode == CONVERSATION_MODE_LISTEN) {
        set_state(event->state);
    }

    switch (event->type) {
        case CHAT_UI_EVENT_COMPOSER:
            render_chips(event->text);
            break;
        case CHAT_UI_EVENT_ENDPOINT_PROGRESS:
            if (s_progress_bar != NULL) {
                lv_bar_set_value(s_progress_bar, event->progress_percent, LV_ANIM_ON);
            }
            break;
        case CHAT_UI_EVENT_USER_MESSAGE:
            add_message(false, event->text);
            break;
        case CHAT_UI_EVENT_ASSISTANT_START:
            stop_thinking();
            s_assistant_text[0] = '\0';
            s_thinking_label = add_message(true, ".");
            if (s_thinking_label != NULL) {
                s_thinking_timer = lv_timer_create(thinking_timer_cb, 320, NULL);
            }
            break;
        case CHAT_UI_EVENT_ASSISTANT_DELTA: {
            const bool follow_bottom = s_message_list != NULL &&
                                       lv_obj_get_scroll_bottom(s_message_list) < 24;
            lv_obj_t *label = s_thinking_label;
            if (label == NULL && s_message_count > 0 && s_messages[s_message_count - 1].assistant) {
                label = s_messages[s_message_count - 1].label;
            }
            stop_thinking();
            const size_t used = strlen(s_assistant_text);
            if (used < AI_CHAT_ASSISTANT_MAX_CHARS) {
                strncat(s_assistant_text,
                        event->text,
                        AI_CHAT_ASSISTANT_MAX_CHARS - used);
            }
            if (label != NULL) {
                lv_label_set_text(label, s_assistant_text);
                lv_obj_update_layout(s_message_list);
                if (follow_bottom) {
                    lv_obj_scroll_to_view(s_messages[s_message_count - 1].row, LV_ANIM_OFF);
                }
            }
            break;
        }
        case CHAT_UI_EVENT_ASSISTANT_DONE:
            stop_thinking();
            if (event->shortened && s_message_count > 0) {
                lv_obj_t *label = s_messages[s_message_count - 1].label;
                strlcat(s_assistant_text,
                        "\n\n(response shortened)",
                        sizeof(s_assistant_text));
                lv_label_set_text(label, s_assistant_text);
            }
            if (s_conversation_mode != CONVERSATION_MODE_ASSISTANT) {
                (void)sign_animation_player_play_text(s_assistant_text);
            }
            break;
        case CHAT_UI_EVENT_ERROR:
            stop_thinking();
            if (s_conversation_mode == CONVERSATION_MODE_LISTEN &&
                s_listen_display_label != NULL) {
                lv_label_set_text(s_listen_display_label,
                                  event->text[0] != '\0'
                                      ? event->text
                                      : "Something went wrong. Try again.");
            } else {
                add_message(true,
                            event->text[0] != '\0'
                                ? event->text
                                : "Something went wrong. Tap Retry.");
            }
            break;
        case CHAT_UI_EVENT_WIFI:
            if (s_wifi_label != NULL) {
                if (s_conversation_mode == CONVERSATION_MODE_SIGN) {
                    lv_label_set_text(s_wifi_label, "Local");
                    lv_obj_set_style_text_color(s_wifi_label,
                                                color_hex(0x3fb950),
                                                LV_PART_MAIN);
                    break;
                }
                const bool provisioning = strncmp(event->text, "Setup ", 6) == 0;
                lv_label_set_text(s_wifi_label, provisioning ? "Setup" : event->text);
                lv_obj_set_style_text_color(s_wifi_label,
                                            event->state == CHAT_UI_OFFLINE
                                                ? color_hex(0xff7b72)
                                                : color_hex(0x3fb950),
                                            LV_PART_MAIN);
                if (provisioning) {
                    show_setup_modal(event->text);
                } else if (event->state != CHAT_UI_OFFLINE) {
                    hide_setup_modal();
                }
            }
            break;
        case CHAT_UI_EVENT_PLAY_ANIMATION:
            /* Debug and backend-triggered animations can arrive while Home is
             * active. The player is a child of the AI screen, so reveal that
             * screen before starting it instead of animating an invisible
             * overlay. */
            if (s_ai_screen != NULL && lv_scr_act() != s_ai_screen) {
                lv_scr_load(s_ai_screen);
            }
            const SignAnimationPlayResult result =
                sign_animation_player_play_text(event->text);
            if (result != SIGN_ANIMATION_PLAY_STARTED) {
                report_animation_start_failure(result);
            }
            break;
        case CHAT_UI_EVENT_PLAY_SD_ANIMATION:
        case CHAT_UI_EVENT_PLAY_SD_SKELETAL_ANIMATION:
            if (s_ai_screen != NULL && lv_scr_act() != s_ai_screen) {
                lv_scr_load(s_ai_screen);
            }
            if (!sign_animation_player_play_sd_skeletal_asset(event->text)) {
                set_state(CHAT_UI_READY);
                if (s_listen_display_label != NULL) {
                    lv_label_set_text(s_listen_display_label,
                                      "SD animation asset failed. Check the card and clip.");
                }
            }
            break;
        case CHAT_UI_EVENT_SPEECH_TRANSCRIPT:
            if (s_listen_transcript_label != NULL) {
                lv_label_set_text(s_listen_transcript_label, event->text);
            }
            break;
        case CHAT_UI_EVENT_SPEECH_DISPLAY:
            if (s_listen_display_label != NULL) {
                lv_label_set_text(s_listen_display_label, event->text);
            }
            break;
        case CHAT_UI_EVENT_SPEECH_LEVEL:
            if (s_listen_level_bar != NULL) {
                lv_bar_set_value(s_listen_level_bar, event->progress_percent, LV_ANIM_ON);
            }
            break;
        case CHAT_UI_EVENT_CLEAR:
            sign_animation_player_stop();
            clear_messages(true);
            break;
        case CHAT_UI_EVENT_STATE:
        default:
            break;
    }
}
