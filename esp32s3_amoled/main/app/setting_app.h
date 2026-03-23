#ifndef SETTING_APP_H
#define SETTING_APP_H

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

typedef struct {
    int16_t screen_w;
    int16_t screen_h;
} SettingAppConfig;

bool setting_app_create(lv_obj_t *home_screen, lv_obj_t *setting_screen, const SettingAppConfig *cfg);

lv_obj_t *setting_app_get_screen(void);

void setting_app_request_close(void);

void setting_app_block_save(uint32_t duration_ms);

#endif /* SETTING_APP_H */
