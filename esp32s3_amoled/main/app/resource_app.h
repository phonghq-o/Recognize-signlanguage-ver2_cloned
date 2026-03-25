#ifndef RESOURCE_APP_H
#define RESOURCE_APP_H

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

typedef struct {
    int16_t screen_w;
    int16_t screen_h;
} ResourceAppConfig;

bool resource_app_create(lv_obj_t *home_screen, lv_obj_t *resource_screen, const ResourceAppConfig *cfg);

lv_obj_t *resource_app_get_screen(void);

void resource_app_request_close(void);

#endif /* RESOURCE_APP_H */
