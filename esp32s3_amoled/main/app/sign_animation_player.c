#include "sign_animation_player.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#define SIGN_QUEUE_CAPACITY 24
#define SIGN_TIMER_PERIOD_MS 33
#define SIGN_STAGE_WIDTH 320
#define SIGN_STAGE_HEIGHT 220

typedef enum {
    SIGN_ANIMATION_HELLO = 0,
    SIGN_ANIMATION_YES,
    SIGN_ANIMATION_NO,
    SIGN_ANIMATION_HELP,
    SIGN_ANIMATION_THANKS,
    SIGN_ANIMATION_COUNT
} SignAnimationId;

typedef enum {
    HAND_OPEN = 0,
    HAND_FIST,
    HAND_PINCH,
    HAND_FLAT
} HandShape;

typedef struct {
    int16_t left_elbow_x;
    int16_t left_elbow_y;
    int16_t left_hand_x;
    int16_t left_hand_y;
    int16_t right_elbow_x;
    int16_t right_elbow_y;
    int16_t right_hand_x;
    int16_t right_hand_y;
    HandShape left_shape;
    HandShape right_shape;
} AvatarPose;

typedef struct {
    AvatarPose pose;
    uint16_t duration_ms;
} SignKeyframe;

typedef struct {
    SignAnimationId id;
    const char *word;
    const SignKeyframe *frames;
    size_t frame_count;
} SignAnimation;

typedef struct {
    lv_obj_t *root;
    lv_obj_t *palm;
    lv_obj_t *fingers[3];
} AvatarHand;

#define ARRAY_SIZE(values) (sizeof(values) / sizeof((values)[0]))
#define POSE(lex, ley, lhx, lhy, rex, rey, rhx, rhy, ls, rs) \
    { (lex), (ley), (lhx), (lhy), (rex), (rey), (rhx), (rhy), (ls), (rs) }
#define FRAME(ms, lex, ley, lhx, lhy, rex, rey, rhx, rhy, ls, rs) \
    { POSE((lex), (ley), (lhx), (lhy), (rex), (rey), (rhx), (rhy), (ls), (rs)), (ms) }

static const char *TAG = "SIGN_ANIM";

static const AvatarPose NEUTRAL_POSE =
    POSE(126, 142, 132, 184, 194, 142, 188, 184, HAND_OPEN, HAND_OPEN);

/*
 * These motions are deliberately labelled as a visual prototype.  They show
 * the complete text->token->animation pipeline, but must be replaced or
 * reviewed by fluent signers before being presented as ASL/VSL translations.
 */
static const SignKeyframe HELLO_FRAMES[] = {
    FRAME(260, 126, 142, 132, 184, 210, 102, 205, 58, HAND_OPEN, HAND_OPEN),
    FRAME(360, 126, 142, 132, 184, 238, 104, 275, 62, HAND_OPEN, HAND_OPEN),
    FRAME(260, 126, 142, 132, 184, 210, 102, 205, 58, HAND_OPEN, HAND_OPEN),
    FRAME(360, 126, 142, 132, 184, 238, 104, 275, 62, HAND_OPEN, HAND_OPEN),
    FRAME(300, 126, 142, 132, 184, 194, 142, 188, 184, HAND_OPEN, HAND_OPEN),
};

static const SignKeyframe YES_FRAMES[] = {
    FRAME(250, 126, 142, 132, 184, 212, 126, 232, 100, HAND_OPEN, HAND_FIST),
    FRAME(220, 126, 142, 132, 184, 212, 112, 232, 76, HAND_OPEN, HAND_FIST),
    FRAME(220, 126, 142, 132, 184, 212, 132, 232, 112, HAND_OPEN, HAND_FIST),
    FRAME(220, 126, 142, 132, 184, 212, 112, 232, 76, HAND_OPEN, HAND_FIST),
    FRAME(220, 126, 142, 132, 184, 212, 132, 232, 112, HAND_OPEN, HAND_FIST),
    FRAME(300, 126, 142, 132, 184, 194, 142, 188, 184, HAND_OPEN, HAND_OPEN),
};

static const SignKeyframe NO_FRAMES[] = {
    FRAME(260, 126, 142, 132, 184, 210, 112, 226, 76, HAND_OPEN, HAND_PINCH),
    FRAME(220, 126, 142, 132, 184, 204, 114, 208, 82, HAND_OPEN, HAND_PINCH),
    FRAME(220, 126, 142, 132, 184, 218, 112, 242, 76, HAND_OPEN, HAND_PINCH),
    FRAME(220, 126, 142, 132, 184, 204, 114, 208, 82, HAND_OPEN, HAND_PINCH),
    FRAME(220, 126, 142, 132, 184, 218, 112, 242, 76, HAND_OPEN, HAND_PINCH),
    FRAME(300, 126, 142, 132, 184, 194, 142, 188, 184, HAND_OPEN, HAND_OPEN),
};

static const SignKeyframe HELP_FRAMES[] = {
    FRAME(300, 142, 142, 158, 166, 184, 140, 162, 150, HAND_FLAT, HAND_FIST),
    FRAME(380, 140, 120, 158, 134, 182, 118, 162, 118, HAND_FLAT, HAND_FIST),
    FRAME(300, 142, 142, 158, 166, 184, 140, 162, 150, HAND_FLAT, HAND_FIST),
    FRAME(380, 140, 120, 158, 134, 182, 118, 162, 118, HAND_FLAT, HAND_FIST),
    FRAME(320, 126, 142, 132, 184, 194, 142, 188, 184, HAND_OPEN, HAND_OPEN),
};

static const SignKeyframe THANKS_FRAMES[] = {
    FRAME(300, 126, 142, 132, 184, 202, 106, 188, 72, HAND_OPEN, HAND_FLAT),
    FRAME(430, 126, 142, 132, 184, 226, 128, 260, 116, HAND_OPEN, HAND_FLAT),
    FRAME(300, 126, 142, 132, 184, 202, 106, 188, 72, HAND_OPEN, HAND_FLAT),
    FRAME(430, 126, 142, 132, 184, 226, 128, 260, 116, HAND_OPEN, HAND_FLAT),
    FRAME(320, 126, 142, 132, 184, 194, 142, 188, 184, HAND_OPEN, HAND_OPEN),
};

static const SignAnimation ANIMATIONS[] = {
    {SIGN_ANIMATION_HELLO, "HELLO", HELLO_FRAMES, ARRAY_SIZE(HELLO_FRAMES)},
    {SIGN_ANIMATION_YES, "YES", YES_FRAMES, ARRAY_SIZE(YES_FRAMES)},
    {SIGN_ANIMATION_NO, "NO", NO_FRAMES, ARRAY_SIZE(NO_FRAMES)},
    {SIGN_ANIMATION_HELP, "HELP", HELP_FRAMES, ARRAY_SIZE(HELP_FRAMES)},
    {SIGN_ANIMATION_THANKS, "THANKS", THANKS_FRAMES, ARRAY_SIZE(THANKS_FRAMES)},
};

typedef struct {
    const char *alias;
    SignAnimationId id;
} SignAlias;

static const SignAlias ALIASES[] = {
    {"hello", SIGN_ANIMATION_HELLO},
    {"hi", SIGN_ANIMATION_HELLO},
    {"hey", SIGN_ANIMATION_HELLO},
    {"yes", SIGN_ANIMATION_YES},
    {"yeah", SIGN_ANIMATION_YES},
    {"yep", SIGN_ANIMATION_YES},
    {"ok", SIGN_ANIMATION_YES},
    {"okay", SIGN_ANIMATION_YES},
    {"no", SIGN_ANIMATION_NO},
    {"nope", SIGN_ANIMATION_NO},
    {"not", SIGN_ANIMATION_NO},
    {"never", SIGN_ANIMATION_NO},
    {"help", SIGN_ANIMATION_HELP},
    {"assist", SIGN_ANIMATION_HELP},
    {"assistance", SIGN_ANIMATION_HELP},
    {"thank", SIGN_ANIMATION_THANKS},
    {"thanks", SIGN_ANIMATION_THANKS},
    {"thankful", SIGN_ANIMATION_THANKS},
};

static lv_obj_t *s_overlay = NULL;
static lv_obj_t *s_word_label = NULL;
static lv_obj_t *s_sequence_label = NULL;
static lv_obj_t *s_progress_bar = NULL;
static lv_obj_t *s_primary_label = NULL;
static lv_obj_t *s_left_arm = NULL;
static lv_obj_t *s_right_arm = NULL;
static lv_point_t s_left_arm_points[3];
static lv_point_t s_right_arm_points[3];
static AvatarHand s_left_hand = {};
static AvatarHand s_right_hand = {};
static lv_timer_t *s_timer = NULL;

static SignAnimationId s_queue[SIGN_QUEUE_CAPACITY];
static size_t s_queue_count = 0;
static size_t s_queue_index = 0;
static size_t s_frame_index = 0;
static AvatarPose s_from_pose;
static AvatarPose s_to_pose;
static uint32_t s_transition_started_at = 0;
static bool s_playing = false;
static SignAnimationFinishedCallback s_finished_callback = NULL;
static void *s_finished_user_data = NULL;

static lv_color_t color_hex(uint32_t hex)
{
    return lv_color_hex(hex);
}

static int16_t interpolate_i16(int16_t from, int16_t to, uint32_t amount_256)
{
    return (int16_t)(from + (((int32_t)to - from) * (int32_t)amount_256) / 256);
}

static AvatarPose interpolate_pose(const AvatarPose *from,
                                   const AvatarPose *to,
                                   uint32_t amount_256)
{
    AvatarPose pose = *to;
    pose.left_elbow_x = interpolate_i16(from->left_elbow_x, to->left_elbow_x, amount_256);
    pose.left_elbow_y = interpolate_i16(from->left_elbow_y, to->left_elbow_y, amount_256);
    pose.left_hand_x = interpolate_i16(from->left_hand_x, to->left_hand_x, amount_256);
    pose.left_hand_y = interpolate_i16(from->left_hand_y, to->left_hand_y, amount_256);
    pose.right_elbow_x = interpolate_i16(from->right_elbow_x, to->right_elbow_x, amount_256);
    pose.right_elbow_y = interpolate_i16(from->right_elbow_y, to->right_elbow_y, amount_256);
    pose.right_hand_x = interpolate_i16(from->right_hand_x, to->right_hand_x, amount_256);
    pose.right_hand_y = interpolate_i16(from->right_hand_y, to->right_hand_y, amount_256);
    return pose;
}

static void set_finger_visible(lv_obj_t *finger, bool visible)
{
    if (visible) {
        lv_obj_clear_flag(finger, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(finger, LV_OBJ_FLAG_HIDDEN);
    }
}

static void set_hand_shape(AvatarHand *hand, HandShape shape)
{
    if (hand == NULL || hand->root == NULL) {
        return;
    }

    lv_obj_set_size(hand->palm, shape == HAND_FLAT ? 22 : 20, shape == HAND_FLAT ? 14 : 20);
    lv_obj_set_pos(hand->palm, shape == HAND_FLAT ? 4 : 5, shape == HAND_FLAT ? 18 : 14);
    for (size_t i = 0; i < ARRAY_SIZE(hand->fingers); ++i) {
        set_finger_visible(hand->fingers[i], shape != HAND_FIST);
    }

    if (shape == HAND_PINCH) {
        set_finger_visible(hand->fingers[2], false);
        lv_obj_set_pos(hand->fingers[0], 9, 4);
        lv_obj_set_pos(hand->fingers[1], 16, 7);
    } else if (shape == HAND_FLAT) {
        lv_obj_set_pos(hand->fingers[0], 5, 5);
        lv_obj_set_pos(hand->fingers[1], 12, 3);
        lv_obj_set_pos(hand->fingers[2], 19, 5);
    } else {
        lv_obj_set_pos(hand->fingers[0], 5, 2);
        lv_obj_set_pos(hand->fingers[1], 12, 0);
        lv_obj_set_pos(hand->fingers[2], 19, 2);
    }
}

static void apply_pose(const AvatarPose *pose)
{
    if (pose == NULL || s_left_arm == NULL || s_right_arm == NULL) {
        return;
    }

    /* Invalidate the previous line bounds before mutating the shared point
     * arrays.  Otherwise a shrinking/moving line can leave stale pixels.
     */
    lv_obj_invalidate(s_left_arm);
    lv_obj_invalidate(s_right_arm);
    s_left_arm_points[0] = (lv_point_t){132, 112};
    s_left_arm_points[1] = (lv_point_t){pose->left_elbow_x, pose->left_elbow_y};
    s_left_arm_points[2] = (lv_point_t){pose->left_hand_x, pose->left_hand_y};
    s_right_arm_points[0] = (lv_point_t){188, 112};
    s_right_arm_points[1] = (lv_point_t){pose->right_elbow_x, pose->right_elbow_y};
    s_right_arm_points[2] = (lv_point_t){pose->right_hand_x, pose->right_hand_y};
    lv_line_set_points(s_left_arm, s_left_arm_points, ARRAY_SIZE(s_left_arm_points));
    lv_line_set_points(s_right_arm, s_right_arm_points, ARRAY_SIZE(s_right_arm_points));

    lv_obj_set_pos(s_left_hand.root, pose->left_hand_x - 15, pose->left_hand_y - 20);
    lv_obj_set_pos(s_right_hand.root, pose->right_hand_x - 15, pose->right_hand_y - 20);
    set_hand_shape(&s_left_hand, pose->left_shape);
    set_hand_shape(&s_right_hand, pose->right_shape);
}

static AvatarHand create_hand(lv_obj_t *parent)
{
    AvatarHand hand = {};
    hand.root = lv_obj_create(parent);
    lv_obj_set_size(hand.root, 30, 40);
    lv_obj_set_style_bg_opa(hand.root, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(hand.root, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(hand.root, 0, LV_PART_MAIN);
    lv_obj_clear_flag(hand.root, LV_OBJ_FLAG_SCROLLABLE);

    hand.palm = lv_obj_create(hand.root);
    lv_obj_set_size(hand.palm, 20, 20);
    lv_obj_set_pos(hand.palm, 5, 14);
    lv_obj_set_style_radius(hand.palm, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(hand.palm, color_hex(0xffc6a5), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(hand.palm, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(hand.palm, 0, LV_PART_MAIN);
    lv_obj_clear_flag(hand.palm, LV_OBJ_FLAG_SCROLLABLE);

    for (size_t i = 0; i < ARRAY_SIZE(hand.fingers); ++i) {
        hand.fingers[i] = lv_obj_create(hand.root);
        lv_obj_set_size(hand.fingers[i], 6, 18);
        lv_obj_set_pos(hand.fingers[i], 5 + (int16_t)i * 7, i == 1 ? 0 : 2);
        lv_obj_set_style_radius(hand.fingers[i], 4, LV_PART_MAIN);
        lv_obj_set_style_bg_color(hand.fingers[i], color_hex(0xffc6a5), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(hand.fingers[i], LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_width(hand.fingers[i], 0, LV_PART_MAIN);
        lv_obj_clear_flag(hand.fingers[i], LV_OBJ_FLAG_SCROLLABLE);
    }
    return hand;
}

static const SignAnimation *animation_for_id(SignAnimationId id)
{
    for (size_t i = 0; i < ARRAY_SIZE(ANIMATIONS); ++i) {
        if (ANIMATIONS[i].id == id) {
            return &ANIMATIONS[i];
        }
    }
    return &ANIMATIONS[0];
}

static bool animation_for_token(const char *token, SignAnimationId *out_id)
{
    for (size_t i = 0; i < ARRAY_SIZE(ALIASES); ++i) {
        if (strcmp(token, ALIASES[i].alias) == 0) {
            *out_id = ALIASES[i].id;
            return true;
        }
    }
    return false;
}

static size_t map_text_to_queue(const char *text)
{
    s_queue_count = 0;
    if (text == NULL) {
        return 0;
    }

    char token[24] = {};
    size_t token_length = 0;
    for (const unsigned char *cursor = (const unsigned char *)text;; ++cursor) {
        const int value = *cursor;
        if (isalnum(value)) {
            if (token_length < sizeof(token) - 1) {
                token[token_length++] = (char)tolower(value);
            }
        } else if (token_length > 0) {
            token[token_length] = '\0';
            SignAnimationId id;
            if (animation_for_token(token, &id) && s_queue_count < SIGN_QUEUE_CAPACITY) {
                s_queue[s_queue_count++] = id;
            }
            token_length = 0;
            token[0] = '\0';
        }
        if (value == '\0' || s_queue_count == SIGN_QUEUE_CAPACITY) {
            break;
        }
    }
    return s_queue_count;
}

static void update_sequence_label(void)
{
    if (s_sequence_label == NULL) {
        return;
    }
    char sequence[96] = {};
    for (size_t i = 0; i < s_queue_count; ++i) {
        const SignAnimation *animation = animation_for_id(s_queue[i]);
        if (i > 0) {
            strlcat(sequence, "  ", sizeof(sequence));
        }
        strlcat(sequence, animation->word, sizeof(sequence));
    }
    lv_label_set_text(s_sequence_label, sequence);
}

static void finish_playback(void)
{
    s_playing = false;
    if (s_timer != NULL) {
        lv_timer_del(s_timer);
        s_timer = NULL;
    }
    apply_pose(&NEUTRAL_POSE);
    lv_label_set_text(s_word_label, "Finished");
    lv_label_set_text(s_primary_label, "Replay");
    lv_bar_set_value(s_progress_bar, 100, LV_ANIM_ON);
    ESP_LOGI(TAG, "Animation sequence complete (%u signs)", (unsigned)s_queue_count);
    if (s_finished_callback != NULL) {
        s_finished_callback(s_finished_user_data);
    }
}

static void begin_current_animation(void)
{
    if (s_queue_index >= s_queue_count) {
        finish_playback();
        return;
    }

    const SignAnimation *animation = animation_for_id(s_queue[s_queue_index]);
    s_frame_index = 0;
    s_from_pose = NEUTRAL_POSE;
    s_to_pose = animation->frames[0].pose;
    s_transition_started_at = lv_tick_get();
    apply_pose(&s_from_pose);
    lv_label_set_text_fmt(s_word_label,
                          "%s   %u/%u",
                          animation->word,
                          (unsigned)(s_queue_index + 1),
                          (unsigned)s_queue_count);
    lv_label_set_text(s_primary_label, "Skip");
}

static void animation_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (!s_playing || s_queue_index >= s_queue_count) {
        finish_playback();
        return;
    }

    const SignAnimation *animation = animation_for_id(s_queue[s_queue_index]);
    const SignKeyframe *frame = &animation->frames[s_frame_index];
    const uint32_t elapsed = lv_tick_elaps(s_transition_started_at);
    const uint32_t amount = elapsed >= frame->duration_ms
                                ? 256
                                : (elapsed * 256U) / frame->duration_ms;
    const AvatarPose pose = interpolate_pose(&s_from_pose, &s_to_pose, amount);
    apply_pose(&pose);

    const uint32_t frame_fraction = ((uint32_t)s_frame_index * 100U +
                                     (amount * 100U) / 256U) /
                                    animation->frame_count;
    const uint32_t total_progress = ((uint32_t)s_queue_index * 100U + frame_fraction) /
                                    s_queue_count;
    lv_bar_set_value(s_progress_bar, (int32_t)total_progress, LV_ANIM_OFF);

    if (amount < 256) {
        return;
    }

    s_from_pose = s_to_pose;
    ++s_frame_index;
    if (s_frame_index >= animation->frame_count) {
        ++s_queue_index;
        begin_current_animation();
        return;
    }
    s_to_pose = animation->frames[s_frame_index].pose;
    s_transition_started_at = lv_tick_get();
}

static void start_queue(void)
{
    if (s_queue_count == 0 || s_overlay == NULL) {
        return;
    }
    if (s_timer != NULL) {
        lv_timer_del(s_timer);
        s_timer = NULL;
    }
    s_queue_index = 0;
    s_playing = true;
    update_sequence_label();
    lv_bar_set_value(s_progress_bar, 0, LV_ANIM_OFF);
    lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_overlay);
    begin_current_animation();
    s_timer = lv_timer_create(animation_timer_cb, SIGN_TIMER_PERIOD_MS, NULL);
    ESP_LOGI(TAG, "Playing %u mapped signs", (unsigned)s_queue_count);
}

static void primary_button_cb(lv_event_t *event)
{
    (void)event;
    if (s_playing) {
        ++s_queue_index;
        begin_current_animation();
    } else {
        start_queue();
    }
}

static void close_button_cb(lv_event_t *event)
{
    (void)event;
    sign_animation_player_stop();
}

static lv_obj_t *create_button(lv_obj_t *parent,
                               const char *text,
                               lv_event_cb_t callback,
                               lv_obj_t **out_label)
{
    lv_obj_t *button = lv_btn_create(parent);
    lv_obj_set_size(button, 116, 34);
    lv_obj_set_style_radius(button, 10, LV_PART_MAIN);
    lv_obj_set_style_bg_color(button, color_hex(0x21262d), LV_PART_MAIN);
    lv_obj_set_style_shadow_width(button, 0, LV_PART_MAIN);
    lv_obj_add_event_cb(button, callback, LV_EVENT_CLICKED, NULL);
    lv_obj_t *label = lv_label_create(button);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_center(label);
    if (out_label != NULL) {
        *out_label = label;
    }
    return button;
}

bool sign_animation_player_create(lv_obj_t *parent,
                                  int16_t x,
                                  int16_t y,
                                  int16_t width,
                                  int16_t height)
{
    if (parent == NULL || width < SIGN_STAGE_WIDTH + 16 || height < 300) {
        return false;
    }

    s_overlay = lv_obj_create(parent);
    lv_obj_set_pos(s_overlay, x, y);
    lv_obj_set_size(s_overlay, width, height);
    lv_obj_set_style_bg_color(s_overlay, color_hex(0x0d1117), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_overlay, color_hex(0x58a6ff), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_overlay, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(s_overlay, 14, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_overlay, 0, LV_PART_MAIN);
    lv_obj_clear_flag(s_overlay, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *caption = lv_label_create(s_overlay);
    lv_label_set_text(caption, "Prototype sign interpreter");
    lv_obj_set_style_text_color(caption, color_hex(0x8b949e), LV_PART_MAIN);
    lv_obj_set_style_text_font(caption, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_align(caption, LV_ALIGN_TOP_LEFT, 12, 8);

    s_word_label = lv_label_create(s_overlay);
    lv_label_set_text(s_word_label, "Ready");
    lv_obj_set_style_text_color(s_word_label, color_hex(0xf0f6fc), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_word_label, &lv_font_montserrat_18, LV_PART_MAIN);
    lv_obj_align(s_word_label, LV_ALIGN_TOP_RIGHT, -12, 5);

    lv_obj_t *stage = lv_obj_create(s_overlay);
    lv_obj_set_size(stage, SIGN_STAGE_WIDTH, SIGN_STAGE_HEIGHT);
    lv_obj_align(stage, LV_ALIGN_TOP_MID, 0, 34);
    lv_obj_set_style_bg_color(stage, color_hex(0x161b22), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(stage, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(stage, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(stage, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(stage, 0, LV_PART_MAIN);
    lv_obj_clear_flag(stage, LV_OBJ_FLAG_SCROLLABLE);

    s_left_arm = lv_line_create(stage);
    s_right_arm = lv_line_create(stage);
    lv_obj_set_style_line_color(s_left_arm, color_hex(0x58a6ff), LV_PART_MAIN);
    lv_obj_set_style_line_color(s_right_arm, color_hex(0x58a6ff), LV_PART_MAIN);
    lv_obj_set_style_line_width(s_left_arm, 13, LV_PART_MAIN);
    lv_obj_set_style_line_width(s_right_arm, 13, LV_PART_MAIN);
    lv_obj_set_style_line_rounded(s_left_arm, true, LV_PART_MAIN);
    lv_obj_set_style_line_rounded(s_right_arm, true, LV_PART_MAIN);

    lv_obj_t *torso = lv_obj_create(stage);
    lv_obj_set_pos(torso, 126, 104);
    lv_obj_set_size(torso, 68, 108);
    lv_obj_set_style_radius(torso, 28, LV_PART_MAIN);
    lv_obj_set_style_bg_color(torso, color_hex(0x1f6feb), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(torso, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(torso, 0, LV_PART_MAIN);
    lv_obj_clear_flag(torso, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *head = lv_obj_create(stage);
    lv_obj_set_pos(head, 133, 28);
    lv_obj_set_size(head, 54, 64);
    lv_obj_set_style_radius(head, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(head, color_hex(0xffc6a5), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(head, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(head, 0, LV_PART_MAIN);
    lv_obj_clear_flag(head, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *face = lv_label_create(head);
    lv_label_set_text(face, "o  o\n --");
    lv_obj_set_style_text_color(face, color_hex(0x24292f), LV_PART_MAIN);
    lv_obj_set_style_text_font(face, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_align(face, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_center(face);

    s_left_hand = create_hand(stage);
    s_right_hand = create_hand(stage);
    apply_pose(&NEUTRAL_POSE);

    s_sequence_label = lv_label_create(s_overlay);
    lv_obj_set_width(s_sequence_label, width - 24);
    lv_label_set_long_mode(s_sequence_label, LV_LABEL_LONG_DOT);
    lv_label_set_text(s_sequence_label, "HELLO  YES  NO  HELP  THANKS");
    lv_obj_set_style_text_color(s_sequence_label, color_hex(0x8b949e), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_sequence_label, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_style_text_align(s_sequence_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_align(s_sequence_label, LV_ALIGN_TOP_MID, 0, 258);

    s_progress_bar = lv_bar_create(s_overlay);
    lv_obj_set_size(s_progress_bar, width - 24, 4);
    lv_obj_align(s_progress_bar, LV_ALIGN_TOP_MID, 0, 278);
    lv_bar_set_range(s_progress_bar, 0, 100);
    lv_bar_set_value(s_progress_bar, 0, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(s_progress_bar, color_hex(0x30363d), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_progress_bar, color_hex(0x58a6ff), LV_PART_INDICATOR);

    lv_obj_t *primary = create_button(s_overlay, "Skip", primary_button_cb, &s_primary_label);
    lv_obj_align(primary, LV_ALIGN_BOTTOM_LEFT, 42, -6);
    lv_obj_t *close = create_button(s_overlay, "Close", close_button_cb, NULL);
    lv_obj_align(close, LV_ALIGN_BOTTOM_RIGHT, -42, -6);

    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    return true;
}

size_t sign_animation_player_play_text(const char *text)
{
    if (s_overlay == NULL || text == NULL) {
        ESP_LOGE(TAG, "Animation player is not available");
        return 0;
    }
    const size_t mapped = map_text_to_queue(text);
    if (mapped > 0) {
        start_queue();
    } else {
        ESP_LOGI(TAG, "No supported sign words in assistant text");
    }
    return mapped;
}

void sign_animation_player_stop(void)
{
    s_playing = false;
    if (s_timer != NULL) {
        lv_timer_del(s_timer);
        s_timer = NULL;
    }
    if (s_overlay != NULL) {
        apply_pose(&NEUTRAL_POSE);
        lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_HIDDEN);
    }
}

bool sign_animation_player_is_playing(void)
{
    return s_playing;
}

void sign_animation_player_set_finished_callback(SignAnimationFinishedCallback callback,
                                                   void *user_data)
{
    s_finished_callback = callback;
    s_finished_user_data = user_data;
}

size_t sign_animation_player_supported_word_count(void)
{
    return ARRAY_SIZE(ANIMATIONS);
}

const char *sign_animation_player_supported_word(size_t index)
{
    return index < ARRAY_SIZE(ANIMATIONS) ? ANIMATIONS[index].word : NULL;
}
