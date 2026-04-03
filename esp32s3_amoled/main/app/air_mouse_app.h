#ifndef AIR_MOUSE_APP_H
#define AIR_MOUSE_APP_H

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"
#include "services_ble_hid_mouse.h"

typedef struct {
    int16_t screen_w;
    int16_t screen_h;
} AirMouseAppConfig;

bool air_mouse_app_create(lv_obj_t *home_screen, lv_obj_t *air_mouse_screen, const AirMouseAppConfig *cfg);

lv_obj_t *air_mouse_app_get_screen(void);

void air_mouse_app_request_close(void);

#endif /* AIR_MOUSE_APP_H */
