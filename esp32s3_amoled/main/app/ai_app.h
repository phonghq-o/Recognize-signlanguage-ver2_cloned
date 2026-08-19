#ifndef AI_APP_H
#define AI_APP_H

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "chat_types.h"

typedef struct {
    int16_t screen_w;
    int16_t screen_h;
} AiAppConfig;

bool ai_app_create(lv_obj_t *home_screen, lv_obj_t *ai_screen, const AiAppConfig *cfg);

lv_obj_t *ai_app_get_screen(void);

void ai_app_request_close(void);

void ai_app_set_inference_log(int sample_id,
                              int predicted_label,
                              int actual_label,
                              int64_t infer_us);

void ai_app_handle_chat_event(const ChatUiEvent *event);

#endif /* AI_APP_H */
