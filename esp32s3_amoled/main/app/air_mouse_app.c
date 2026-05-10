#include "air_mouse_app.h"

#include <stdio.h>

#include "services_ble_gatt.h"
#include "services_ble_mode.h"
#include "services_flexsensor.h"
#include "esp_log.h"

static const char *TAG = "AIR_MOUSE_APP";

static lv_obj_t *s_home_screen = NULL;
static lv_obj_t *s_air_mouse_screen = NULL;
static lv_obj_t *s_air_mouse_icon = NULL;
static lv_obj_t *s_name_label = NULL;
static lv_obj_t *s_state_label = NULL;
static lv_obj_t *s_remote_label = NULL;
static lv_obj_t *s_toggle_label = NULL;
static lv_obj_t *s_toggle_switch = NULL;
static lv_obj_t *s_left_btn = NULL;
static lv_obj_t *s_right_btn = NULL;
static lv_obj_t *s_scroll_slider = NULL;
static lv_obj_t *s_thresh_left_on_slider = NULL;
static lv_obj_t *s_thresh_left_off_slider = NULL;
static lv_obj_t *s_thresh_right_on_slider = NULL;
static lv_obj_t *s_thresh_right_off_slider = NULL;
static lv_obj_t *s_thresh_left_on_value = NULL;
static lv_obj_t *s_thresh_left_off_value = NULL;
static lv_obj_t *s_thresh_right_on_value = NULL;
static lv_obj_t *s_thresh_right_off_value = NULL;
static lv_obj_t *s_scale_slider = NULL;
static lv_obj_t *s_scale_value = NULL;
static bool s_syncing_switch = false;
static bool s_syncing_thresholds = false;
static bool s_syncing_scale = false;
static float s_threshold_left_on = 65.0f;
static float s_threshold_left_off = 70.0f;
static float s_threshold_right_on = 70.0f;
static float s_threshold_right_off = 75.0f;
static float s_live_flex_left = 0.0f;
static float s_live_flex_right = 0.0f;
static float s_sensitivity_scale = 0.05f;
static bool s_transitioning = false;
static lv_timer_t *s_open_timer = NULL;
static lv_obj_t *s_close_overlay = NULL;
static bool s_close_anim_running = false;
static lv_timer_t *s_close_anim_timeout_timer = NULL;
static uint8_t s_button_state = 0;
static int16_t s_scroll_last = 0;
static int16_t s_icon_x = 12;
static int16_t s_icon_y = 234;
static int16_t s_icon_w = 168;
static int16_t s_icon_h = 72;
static int16_t s_screen_w = 0;
static int16_t s_screen_h = 0;

static void air_mouse_open_event_cb(lv_event_t *e);
static void air_mouse_open_timer_cb(lv_timer_t *t);
static void air_mouse_refresh_timer_cb(lv_timer_t *t);
static void air_mouse_toggle_event_cb(lv_event_t *e);
static void air_mouse_button_event_cb(lv_event_t *e);
//static void air_mouse_scroll_event_cb(lv_event_t *e);
static void air_mouse_threshold_event_cb(lv_event_t *e);
static void air_mouse_scale_event_cb(lv_event_t *e);
static void icon_anim_set_zoom(void *obj, int32_t value);
static void close_anim_set_x(void *obj, int32_t value);
static void close_anim_set_y(void *obj, int32_t value);
static void close_anim_set_w(void *obj, int32_t value);
static void close_anim_set_h(void *obj, int32_t value);
static void close_anim_cleanup(lv_anim_t *a);
static void close_anim_timeout_cb(lv_timer_t *t);
static void start_close_to_home_animation(void);
static void air_mouse_set_status(const BleHidMouseStatus *status);
static void air_mouse_update_threshold_labels(void);
static void air_mouse_sync_button_visuals(uint8_t buttons);

static void air_mouse_sync_button_visuals(uint8_t buttons)
{
    if (s_left_btn != NULL) {
        if ((buttons & 0x01U) != 0U) {
            lv_obj_add_state(s_left_btn, LV_STATE_CHECKED);
        } else {
            lv_obj_clear_state(s_left_btn, LV_STATE_CHECKED);
        }
    }

    if (s_right_btn != NULL) {
        if ((buttons & 0x02U) != 0U) {
            lv_obj_add_state(s_right_btn, LV_STATE_CHECKED);
        } else {
            lv_obj_clear_state(s_right_btn, LV_STATE_CHECKED);
        }
    }
}

static void air_mouse_update_threshold_labels(void)
{
    int32_t left_on_i = (int32_t)(s_threshold_left_on + 0.5f);
    int32_t left_off_i = (int32_t)(s_threshold_left_off + 0.5f);
    int32_t right_on_i = (int32_t)(s_threshold_right_on + 0.5f);
    int32_t right_off_i = (int32_t)(s_threshold_right_off + 0.5f);
    int32_t live_left_i = (int32_t)(s_live_flex_left + 0.5f);
    int32_t live_right_i = (int32_t)(s_live_flex_right + 0.5f);

    if (s_thresh_left_on_value != NULL) {
        lv_label_set_text_fmt(s_thresh_left_on_value, "%ld|%ld", (long)left_on_i, (long)live_left_i);
    }
    if (s_thresh_left_off_value != NULL) {
        lv_label_set_text_fmt(s_thresh_left_off_value, "%ld|%ld", (long)left_off_i, (long)live_left_i);
    }
    if (s_thresh_right_on_value != NULL) {
        lv_label_set_text_fmt(s_thresh_right_on_value, "%ld|%ld", (long)right_on_i, (long)live_right_i);
    }
    if (s_thresh_right_off_value != NULL) {
        lv_label_set_text_fmt(s_thresh_right_off_value, "%ld|%ld", (long)right_off_i, (long)live_right_i);
    }
}

static void air_mouse_open_event_cb(lv_event_t *e)
{
    (void)e;
    if (s_air_mouse_screen == NULL || s_air_mouse_icon == NULL || s_transitioning || s_close_anim_running) {
        return;
    }

    ESP_LOGI(TAG, "LCD: open Air Mouse screen");

    s_transitioning = true;

    lv_anim_t anim_w;
    lv_anim_init(&anim_w);
    lv_anim_set_var(&anim_w, s_air_mouse_icon);
    lv_anim_set_values(&anim_w, 256, 360);
    lv_anim_set_time(&anim_w, 50);
    lv_anim_set_exec_cb(&anim_w, icon_anim_set_zoom);
    lv_anim_start(&anim_w);

    if (s_open_timer != NULL) {
        lv_timer_del(s_open_timer);
        s_open_timer = NULL;
    }

    s_open_timer = lv_timer_create_basic();
    lv_timer_set_repeat_count(s_open_timer, 1);
    lv_timer_set_period(s_open_timer, 50);
    lv_timer_set_cb(s_open_timer, air_mouse_open_timer_cb);
}

static void air_mouse_open_timer_cb(lv_timer_t *t)
{
    if (t == s_open_timer) {
        s_open_timer = NULL;
    }

    if (s_air_mouse_icon != NULL) {
        lv_obj_set_style_transform_zoom(s_air_mouse_icon, 256, LV_PART_MAIN);
    }

    if (s_close_anim_running) {
        s_transitioning = false;
        return;
    }

    if (s_air_mouse_screen != NULL) {
        lv_scr_load(s_air_mouse_screen);
    }

    s_transitioning = false;
}

static void icon_anim_set_zoom(void *obj, int32_t value)
{
    lv_obj_set_style_transform_zoom((lv_obj_t *)obj, (lv_coord_t)value, LV_PART_MAIN);
}

static void close_anim_set_x(void *obj, int32_t value)
{
    lv_obj_set_x((lv_obj_t *)obj, (lv_coord_t)value);
}

static void close_anim_set_y(void *obj, int32_t value)
{
    lv_obj_set_y((lv_obj_t *)obj, (lv_coord_t)value);
}

static void close_anim_set_w(void *obj, int32_t value)
{
    lv_obj_set_width((lv_obj_t *)obj, (lv_coord_t)value);
}

static void close_anim_set_h(void *obj, int32_t value)
{
    lv_obj_set_height((lv_obj_t *)obj, (lv_coord_t)value);
}

static void close_anim_cleanup(lv_anim_t *a)
{
    (void)a;
    if (s_close_anim_timeout_timer != NULL) {
        lv_timer_del(s_close_anim_timeout_timer);
        s_close_anim_timeout_timer = NULL;
    }
    if (s_close_overlay != NULL) {
        lv_obj_del(s_close_overlay);
        s_close_overlay = NULL;
    }
    s_close_anim_running = false;
}

static void close_anim_timeout_cb(lv_timer_t *t)
{
    if (t == s_close_anim_timeout_timer) {
        s_close_anim_timeout_timer = NULL;
    }
    if (s_close_anim_running) {
        close_anim_cleanup(NULL);
    }
}

static void start_close_to_home_animation(void)
{
    if (s_home_screen == NULL || s_close_anim_running) {
        return;
    }

    if (s_transitioning) {
        s_transitioning = false;
        if (s_open_timer != NULL) {
            lv_timer_del(s_open_timer);
            s_open_timer = NULL;
        }
        if (s_air_mouse_icon != NULL) {
            lv_anim_del(s_air_mouse_icon, icon_anim_set_zoom);
            lv_obj_set_style_transform_zoom(s_air_mouse_icon, 256, LV_PART_MAIN);
        }
    }

    if (s_close_overlay != NULL) {
        lv_obj_del(s_close_overlay);
        s_close_overlay = NULL;
    }

    s_close_anim_running = true;
    lv_scr_load(s_home_screen);

    int16_t target_x = s_icon_x;
    int16_t target_y = s_icon_y;
    int16_t target_w = s_icon_w;
    int16_t target_h = s_icon_h;
    if (s_air_mouse_icon != NULL) {
        lv_obj_update_layout(s_home_screen);
        lv_area_t icon_area = {};
        lv_obj_get_coords(s_air_mouse_icon, &icon_area);
        target_x = icon_area.x1;
        target_y = icon_area.y1;
        target_w = (int16_t)(icon_area.x2 - icon_area.x1 + 1);
        target_h = (int16_t)(icon_area.y2 - icon_area.y1 + 1);
    }

    s_close_overlay = lv_obj_create(lv_scr_act());
    lv_obj_set_style_bg_color(s_close_overlay, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_close_overlay, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_close_overlay, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_close_overlay, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(s_close_overlay, 8, LV_PART_MAIN);
    lv_obj_clear_flag(s_close_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(s_close_overlay, 0, 0);
    lv_obj_set_size(s_close_overlay, s_screen_w, s_screen_h);

    lv_anim_t anim_x;
    lv_anim_init(&anim_x);
    lv_anim_set_var(&anim_x, s_close_overlay);
    lv_anim_set_values(&anim_x, 0, target_x);
    lv_anim_set_time(&anim_x, 50);
    lv_anim_set_exec_cb(&anim_x, close_anim_set_x);
    lv_anim_start(&anim_x);

    lv_anim_t anim_y;
    lv_anim_init(&anim_y);
    lv_anim_set_var(&anim_y, s_close_overlay);
    lv_anim_set_values(&anim_y, 0, target_y);
    lv_anim_set_time(&anim_y, 50);
    lv_anim_set_exec_cb(&anim_y, close_anim_set_y);
    lv_anim_start(&anim_y);

    lv_anim_t anim_w;
    lv_anim_init(&anim_w);
    lv_anim_set_var(&anim_w, s_close_overlay);
    lv_anim_set_values(&anim_w, s_screen_w, target_w);
    lv_anim_set_time(&anim_w, 50);
    lv_anim_set_exec_cb(&anim_w, close_anim_set_w);
    lv_anim_start(&anim_w);

    lv_anim_t anim_h;
    lv_anim_init(&anim_h);
    lv_anim_set_var(&anim_h, s_close_overlay);
    lv_anim_set_values(&anim_h, s_screen_h, target_h);
    lv_anim_set_time(&anim_h, 50);
    lv_anim_set_exec_cb(&anim_h, close_anim_set_h);
    lv_anim_set_ready_cb(&anim_h, close_anim_cleanup);
    lv_anim_set_deleted_cb(&anim_h, close_anim_cleanup);
    lv_anim_start(&anim_h);

    if (s_close_anim_timeout_timer != NULL) {
        lv_timer_del(s_close_anim_timeout_timer);
        s_close_anim_timeout_timer = NULL;
    }
    s_close_anim_timeout_timer = lv_timer_create_basic();
    lv_timer_set_repeat_count(s_close_anim_timeout_timer, 1);
    lv_timer_set_period(s_close_anim_timeout_timer, 100);
    lv_timer_set_cb(s_close_anim_timeout_timer, close_anim_timeout_cb);
}

static void air_mouse_refresh_timer_cb(lv_timer_t *t)
{
    (void)t;
    BleHidMouseStatus status = {0};
    if (ble_hid_mouse_get_status(&status)) {
        air_mouse_set_status(&status);
    }

    float flex_values[FLEX_SENSOR_COUNT] = {0};
    if (get_latest_flex_values_normalized(flex_values, FLEX_SENSOR_COUNT)) {
        s_live_flex_left = flex_values[1];
        s_live_flex_right = flex_values[2];
        air_mouse_update_threshold_labels();
    }

    float scale_now = 0.0f;
    if (ble_hid_mouse_get_sensitivity_scale(&scale_now)) {
        s_sensitivity_scale = scale_now;
        if (s_scale_slider != NULL) {
            int slider_value = (int)(scale_now * 1000.0f + 0.5f);
            if (slider_value < 1) {
                slider_value = 1;
            } else if (slider_value > 100) {
                slider_value = 100;
            }

            s_syncing_scale = true;
            lv_slider_set_value(s_scale_slider, slider_value, LV_ANIM_OFF);
            s_syncing_scale = false;

            if (s_scale_value != NULL) {
                lv_label_set_text_fmt(s_scale_value, "0.%03d", slider_value);
            }
        }
    }
}

static void air_mouse_toggle_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (s_syncing_switch || s_toggle_switch == NULL) {
        return;
    }

    if (code != LV_EVENT_VALUE_CHANGED) {
        return;
    }

    bool next_enabled = lv_obj_has_state(s_toggle_switch, LV_STATE_CHECKED);
    ESP_LOGI(TAG, "LCD: toggle HID %s", next_enabled ? "ON" : "OFF");
    bool ok = false;
    if (next_enabled) {
        ok = ble_mode_switch_to_hid();
    } else {
        ok = ble_hid_mouse_set_enabled(false);
    }
    if (ok) {
        BleHidMouseStatus refreshed = {0};
        if (ble_hid_mouse_get_status(&refreshed)) {
            air_mouse_set_status(&refreshed);
        }
    }
}

static void air_mouse_button_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    uint32_t mask = (uint32_t)(uintptr_t)lv_event_get_user_data(e);

    if (code == LV_EVENT_PRESSED) {
        s_button_state |= (uint8_t)mask;
        ESP_LOGI(TAG, "LCD: button press mask=0x%02X", (unsigned)mask);
        ble_hid_mouse_set_buttons(s_button_state);
        air_mouse_sync_button_visuals(s_button_state);
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_button_state &= (uint8_t)(~mask);
        ESP_LOGI(TAG, "LCD: button release mask=0x%02X", (unsigned)mask);
        ble_hid_mouse_set_buttons(s_button_state);
        air_mouse_sync_button_visuals(s_button_state);
    }
}

static void air_mouse_scroll_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code != LV_EVENT_RELEASED || s_scroll_slider == NULL) {
        return;
    }

    int16_t value = lv_slider_get_value(s_scroll_slider);
    int16_t delta = (int16_t)(value - s_scroll_last);
    if (delta != 0) {
        if (delta > 127) {
            delta = 127;
        } else if (delta < -127) {
            delta = -127;
        }
        ESP_LOGI(TAG, "LCD: scroll delta=%d", (int)delta);
        ble_hid_mouse_send_scroll((int8_t)delta);
    }

    s_scroll_last = 0;
    lv_slider_set_value(s_scroll_slider, 0, LV_ANIM_OFF);
}

static void air_mouse_threshold_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (s_syncing_thresholds) {
        return;
    }

    const bool commit = (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST);
    if (code != LV_EVENT_VALUE_CHANGED && !commit) {
        return;
    }

    if (s_thresh_left_on_slider == NULL || s_thresh_left_off_slider == NULL ||
        s_thresh_right_on_slider == NULL || s_thresh_right_off_slider == NULL) {
        return;
    }

    int left_on_i = lv_slider_get_value(s_thresh_left_on_slider);
    int left_off_i = lv_slider_get_value(s_thresh_left_off_slider);
    int right_on_i = lv_slider_get_value(s_thresh_right_on_slider);
    int right_off_i = lv_slider_get_value(s_thresh_right_off_slider);

    if (left_on_i >= left_off_i) {
        left_off_i = left_on_i + 1;
        if (left_off_i > 100) {
            left_off_i = 100;
            left_on_i = 99;
            lv_slider_set_value(s_thresh_left_on_slider, left_on_i, LV_ANIM_OFF);
        }
        lv_slider_set_value(s_thresh_left_off_slider, left_off_i, LV_ANIM_OFF);
    }

    if (right_on_i >= right_off_i) {
        right_off_i = right_on_i + 1;
        if (right_off_i > 100) {
            right_off_i = 100;
            right_on_i = 99;
            lv_slider_set_value(s_thresh_right_on_slider, right_on_i, LV_ANIM_OFF);
        }
        lv_slider_set_value(s_thresh_right_off_slider, right_off_i, LV_ANIM_OFF);
    }

    float left_on = (float)left_on_i;
    float left_off = (float)left_off_i;
    float right_on = (float)right_on_i;
    float right_off = (float)right_off_i;
    bool changed = (left_on_i != (int)(s_threshold_left_on + 0.5f)) ||
                   (left_off_i != (int)(s_threshold_left_off + 0.5f)) ||
                   (right_on_i != (int)(s_threshold_right_on + 0.5f)) ||
                   (right_off_i != (int)(s_threshold_right_off + 0.5f));

    if (flexsensor_set_click_thresholds(left_on, left_off, right_on, right_off)) {
        s_threshold_left_on = left_on;
        s_threshold_left_off = left_off;
        s_threshold_right_on = right_on;
        s_threshold_right_off = right_off;
        air_mouse_update_threshold_labels();

        if (commit && changed) {
            flexsensor_save_click_thresholds();
        }
    }
}

static void air_mouse_scale_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (s_syncing_scale || s_scale_slider == NULL) {
        return;
    }

    const bool commit = (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST);
    if (code != LV_EVENT_VALUE_CHANGED && !commit) {
        return;
    }

    int slider_value = lv_slider_get_value(s_scale_slider);
    float next_scale = (float)slider_value / 1000.0f;
    int current_slider = (int)(s_sensitivity_scale * 1000.0f + 0.5f);
    bool changed = (slider_value != current_slider);
    if (!ble_hid_mouse_set_sensitivity_scale(next_scale)) {
        return;
    }

    s_sensitivity_scale = next_scale;
    if (s_scale_value != NULL) {
        lv_label_set_text_fmt(s_scale_value, "0.%03d", slider_value);
    }

    if (commit && changed) {
        ble_hid_mouse_save_sensitivity_scale();
    }
}

bool air_mouse_app_create(lv_obj_t *home_screen, lv_obj_t *air_mouse_screen, const AirMouseAppConfig *cfg)
{
    if (home_screen == NULL || air_mouse_screen == NULL || cfg == NULL) {
        return false;
    }

    s_home_screen = home_screen;
    s_air_mouse_screen = air_mouse_screen;
    s_screen_w = cfg->screen_w;
    s_screen_h = cfg->screen_h;

    s_air_mouse_icon = lv_obj_create(s_home_screen);
    lv_obj_set_size(s_air_mouse_icon, 168, 72);
    lv_obj_align(s_air_mouse_icon, LV_ALIGN_TOP_RIGHT, -12, 234);
    lv_obj_set_style_bg_color(s_air_mouse_icon, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_air_mouse_icon, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_air_mouse_icon, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_air_mouse_icon, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(s_air_mouse_icon, 8, LV_PART_MAIN);
    lv_obj_add_flag(s_air_mouse_icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_air_mouse_icon, air_mouse_open_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_transform_zoom(s_air_mouse_icon, 256, LV_PART_MAIN);
    lv_obj_set_style_transform_pivot_x(s_air_mouse_icon, 168, LV_PART_MAIN);
    lv_obj_set_style_transform_pivot_y(s_air_mouse_icon, 0, LV_PART_MAIN);

    lv_obj_update_layout(s_home_screen);
    lv_area_t icon_area = {};
    lv_obj_get_coords(s_air_mouse_icon, &icon_area);
    s_icon_x = icon_area.x1;
    s_icon_y = icon_area.y1;
    s_icon_w = (int16_t)(icon_area.x2 - icon_area.x1 + 1);
    s_icon_h = (int16_t)(icon_area.y2 - icon_area.y1 + 1);

    lv_obj_t *icon_title = lv_label_create(s_air_mouse_icon);
    lv_label_set_text(icon_title, "AIR MOUSE\nBLE HID");
    lv_obj_set_style_text_color(icon_title, lv_color_white(), LV_PART_MAIN);
    lv_obj_center(icon_title);

    lv_obj_t *title = lv_label_create(s_air_mouse_screen);
    lv_label_set_text(title, "AIR MOUSE");
    lv_obj_set_style_text_color(title, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 12, 12);

    lv_obj_t *info_box = lv_obj_create(s_air_mouse_screen);
    lv_obj_set_pos(info_box, 12, 54);
    lv_obj_set_size(info_box, cfg->screen_w - 24, cfg->screen_h - 66);
    lv_obj_set_style_bg_color(info_box, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(info_box, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(info_box, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(info_box, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(info_box, 6, LV_PART_MAIN);
    lv_obj_clear_flag(info_box, LV_OBJ_FLAG_SCROLLABLE);

    s_name_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_name_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_name_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(s_name_label, LV_ALIGN_TOP_LEFT, 8, 8);

    s_state_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_state_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_state_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(s_state_label, LV_ALIGN_TOP_LEFT, 8, 40);

    s_remote_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_remote_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_remote_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(s_remote_label, LV_ALIGN_TOP_LEFT, 8, 64);

    s_toggle_label = lv_label_create(info_box);
    lv_label_set_text(s_toggle_label, "BLE HID: --");
    lv_obj_set_style_text_color(s_toggle_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_toggle_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(s_toggle_label, LV_ALIGN_TOP_LEFT, 8, 96);

    s_toggle_switch = lv_switch_create(info_box);
    lv_obj_set_size(s_toggle_switch, 96, 30);
    lv_obj_align(s_toggle_switch, LV_ALIGN_TOP_RIGHT, -10, 6);
    lv_obj_set_style_bg_color(s_toggle_switch, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_toggle_switch, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_toggle_switch, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_toggle_switch, 2, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_toggle_switch, lv_color_white(), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_toggle_switch, LV_OPA_30, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_toggle_switch, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s_toggle_switch, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_move_foreground(s_toggle_switch);
    lv_obj_add_event_cb(s_toggle_switch, air_mouse_toggle_event_cb, LV_EVENT_VALUE_CHANGED, NULL);

    // lv_obj_t *buttons_label = lv_label_create(info_box);
    // lv_label_set_text(buttons_label, "Buttons");
    // lv_obj_set_style_text_color(buttons_label, lv_color_white(), LV_PART_MAIN);
    // lv_obj_set_style_text_font(buttons_label, &lv_font_montserrat_14, LV_PART_MAIN);
    // lv_obj_align(buttons_label, LV_ALIGN_TOP_LEFT, 8, 130);

    s_left_btn = lv_btn_create(info_box);
    lv_obj_set_size(s_left_btn, 120, 48);
    lv_obj_align(s_left_btn, LV_ALIGN_TOP_LEFT, 8, 126);
    lv_obj_set_style_bg_color(s_left_btn, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_left_btn, lv_color_white(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(s_left_btn, LV_OPA_30, LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_set_style_border_color(s_left_btn, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_left_btn, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(s_left_btn, 6, LV_PART_MAIN);
    lv_obj_add_event_cb(s_left_btn, air_mouse_button_event_cb, LV_EVENT_PRESSED, (void *)(uintptr_t)0x01);
    lv_obj_add_event_cb(s_left_btn, air_mouse_button_event_cb, LV_EVENT_RELEASED, (void *)(uintptr_t)0x01);
    lv_obj_add_event_cb(s_left_btn, air_mouse_button_event_cb, LV_EVENT_PRESS_LOST, (void *)(uintptr_t)0x01);

    lv_obj_t *left_label = lv_label_create(s_left_btn);
    lv_label_set_text(left_label, "LEFT");
    lv_obj_set_style_text_color(left_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_center(left_label);

    s_right_btn = lv_btn_create(info_box);
    lv_obj_set_size(s_right_btn, 120, 48);
    lv_obj_align(s_right_btn, LV_ALIGN_TOP_LEFT, 140, 126);
    lv_obj_set_style_bg_color(s_right_btn, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_right_btn, lv_color_white(), LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(s_right_btn, LV_OPA_30, LV_PART_MAIN | LV_STATE_CHECKED);
    lv_obj_set_style_border_color(s_right_btn, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_right_btn, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(s_right_btn, 6, LV_PART_MAIN);
    lv_obj_add_event_cb(s_right_btn, air_mouse_button_event_cb, LV_EVENT_PRESSED, (void *)(uintptr_t)0x02);
    lv_obj_add_event_cb(s_right_btn, air_mouse_button_event_cb, LV_EVENT_RELEASED, (void *)(uintptr_t)0x02);
    lv_obj_add_event_cb(s_right_btn, air_mouse_button_event_cb, LV_EVENT_PRESS_LOST, (void *)(uintptr_t)0x02);

    lv_obj_t *right_label = lv_label_create(s_right_btn);
    lv_label_set_text(right_label, "RIGHT");
    lv_obj_set_style_text_color(right_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_center(right_label);

    // lv_obj_t *scroll_label = lv_label_create(info_box);
    // lv_label_set_text(scroll_label, "Scroll");
    // lv_obj_set_style_text_color(scroll_label, lv_color_white(), LV_PART_MAIN);
    // lv_obj_set_style_text_font(scroll_label, &lv_font_montserrat_14, LV_PART_MAIN);
    // lv_obj_align(scroll_label, LV_ALIGN_TOP_RIGHT, -5, 50);

    // s_scroll_slider = lv_slider_create(info_box);
    // lv_slider_set_range(s_scroll_slider, -10, 10);
    // lv_slider_set_value(s_scroll_slider, 0, LV_ANIM_OFF);
    // lv_obj_set_size(s_scroll_slider, 20, 120);
    // lv_obj_align(s_scroll_slider, LV_ALIGN_TOP_RIGHT, -16, 136);
    // lv_obj_set_style_bg_color(s_scroll_slider, lv_color_black(), LV_PART_MAIN);
    // lv_obj_set_style_border_color(s_scroll_slider, lv_color_white(), LV_PART_MAIN);
    // lv_obj_set_style_border_width(s_scroll_slider, 2, LV_PART_MAIN);
    // lv_obj_set_style_bg_color(s_scroll_slider, lv_color_white(), LV_PART_INDICATOR);
    // lv_obj_set_style_bg_opa(s_scroll_slider, LV_OPA_30, LV_PART_INDICATOR);
    // lv_obj_set_style_bg_color(s_scroll_slider, lv_color_white(), LV_PART_KNOB);
    // lv_obj_set_style_bg_opa(s_scroll_slider, LV_OPA_COVER, LV_PART_KNOB);
    // lv_obj_add_event_cb(s_scroll_slider, air_mouse_scroll_event_cb, LV_EVENT_RELEASED, NULL);

    // lv_obj_t *threshold_title = lv_label_create(info_box);
    // lv_label_set_text(threshold_title, "Click Threshold (normalized)");
    // lv_obj_set_style_text_color(threshold_title, lv_color_white(), LV_PART_MAIN);
    // lv_obj_set_style_text_font(threshold_title, &lv_font_montserrat_14, LV_PART_MAIN);
    // lv_obj_align(threshold_title, LV_ALIGN_TOP_LEFT, 8, 206);

    lv_obj_t *left_on_label = lv_label_create(info_box);
    lv_label_set_text(left_on_label, "L ON");
    lv_obj_set_style_text_color(left_on_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(left_on_label, LV_ALIGN_TOP_LEFT, 8, 182);

    s_thresh_left_on_slider = lv_slider_create(info_box);
    lv_slider_set_range(s_thresh_left_on_slider, 0, 100);
    lv_obj_set_size(s_thresh_left_on_slider, 184, 20);
    lv_obj_align(s_thresh_left_on_slider, LV_ALIGN_TOP_LEFT, 54, 182);
    lv_obj_add_event_cb(s_thresh_left_on_slider, air_mouse_threshold_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_thresh_left_on_slider, air_mouse_threshold_event_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_thresh_left_on_slider, air_mouse_threshold_event_cb, LV_EVENT_PRESS_LOST, NULL);

    s_thresh_left_on_value = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_thresh_left_on_value, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(s_thresh_left_on_value, LV_ALIGN_TOP_LEFT, 244, 182);

    lv_obj_t *left_off_label = lv_label_create(info_box);
    lv_label_set_text(left_off_label, "L OFF");
    lv_obj_set_style_text_color(left_off_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(left_off_label, LV_ALIGN_TOP_LEFT, 8, 208);

    s_thresh_left_off_slider = lv_slider_create(info_box);
    lv_slider_set_range(s_thresh_left_off_slider, 0, 100);
    lv_obj_set_size(s_thresh_left_off_slider, 184, 20);
    lv_obj_align(s_thresh_left_off_slider, LV_ALIGN_TOP_LEFT, 54, 208);
    lv_obj_add_event_cb(s_thresh_left_off_slider, air_mouse_threshold_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_thresh_left_off_slider, air_mouse_threshold_event_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_thresh_left_off_slider, air_mouse_threshold_event_cb, LV_EVENT_PRESS_LOST, NULL);

    s_thresh_left_off_value = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_thresh_left_off_value, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(s_thresh_left_off_value, LV_ALIGN_TOP_LEFT, 244, 208);

    lv_obj_t *right_on_label = lv_label_create(info_box);
    lv_label_set_text(right_on_label, "R ON");
    lv_obj_set_style_text_color(right_on_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(right_on_label, LV_ALIGN_TOP_LEFT, 8, 234);

    s_thresh_right_on_slider = lv_slider_create(info_box);
    lv_slider_set_range(s_thresh_right_on_slider, 0, 100);
    lv_obj_set_size(s_thresh_right_on_slider, 184, 20);
    lv_obj_align(s_thresh_right_on_slider, LV_ALIGN_TOP_LEFT, 54, 234);
    lv_obj_add_event_cb(s_thresh_right_on_slider, air_mouse_threshold_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_thresh_right_on_slider, air_mouse_threshold_event_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_thresh_right_on_slider, air_mouse_threshold_event_cb, LV_EVENT_PRESS_LOST, NULL);

    s_thresh_right_on_value = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_thresh_right_on_value, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(s_thresh_right_on_value, LV_ALIGN_TOP_LEFT, 244, 234);

    lv_obj_t *right_off_label = lv_label_create(info_box);
    lv_label_set_text(right_off_label, "R OFF");
    lv_obj_set_style_text_color(right_off_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(right_off_label, LV_ALIGN_TOP_LEFT, 8, 260);

    s_thresh_right_off_slider = lv_slider_create(info_box);
    lv_slider_set_range(s_thresh_right_off_slider, 0, 100);
    lv_obj_set_size(s_thresh_right_off_slider, 184, 20);
    lv_obj_align(s_thresh_right_off_slider, LV_ALIGN_TOP_LEFT, 54, 260);
    lv_obj_add_event_cb(s_thresh_right_off_slider, air_mouse_threshold_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_thresh_right_off_slider, air_mouse_threshold_event_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_thresh_right_off_slider, air_mouse_threshold_event_cb, LV_EVENT_PRESS_LOST, NULL);

    s_thresh_right_off_value = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_thresh_right_off_value, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(s_thresh_right_off_value, LV_ALIGN_TOP_LEFT, 244, 260);

    lv_obj_t *scale_label = lv_label_create(info_box);
    lv_label_set_text(scale_label, "Scale");
    lv_obj_set_style_text_color(scale_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(scale_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(scale_label, LV_ALIGN_TOP_LEFT, 8, 286);

    s_scale_slider = lv_slider_create(info_box);
    lv_slider_set_range(s_scale_slider, 1, 100);
    lv_obj_set_size(s_scale_slider, 184, 20);
    lv_obj_align(s_scale_slider, LV_ALIGN_TOP_LEFT, 54, 286);
    lv_obj_add_event_cb(s_scale_slider, air_mouse_scale_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_scale_slider, air_mouse_scale_event_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_scale_slider, air_mouse_scale_event_cb, LV_EVENT_PRESS_LOST, NULL);

    s_scale_value = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_scale_value, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(s_scale_value, LV_ALIGN_TOP_LEFT, 244, 316);

    if (flexsensor_get_click_thresholds(&s_threshold_left_on,
                                        &s_threshold_left_off,
                                        &s_threshold_right_on,
                                        &s_threshold_right_off)) {
        s_syncing_thresholds = true;
        lv_slider_set_value(s_thresh_left_on_slider, (int16_t)s_threshold_left_on, LV_ANIM_OFF);
        lv_slider_set_value(s_thresh_left_off_slider, (int16_t)s_threshold_left_off, LV_ANIM_OFF);
        lv_slider_set_value(s_thresh_right_on_slider, (int16_t)s_threshold_right_on, LV_ANIM_OFF);
        lv_slider_set_value(s_thresh_right_off_slider, (int16_t)s_threshold_right_off, LV_ANIM_OFF);
        s_syncing_thresholds = false;
    }
    air_mouse_update_threshold_labels();

    if (ble_hid_mouse_get_sensitivity_scale(&s_sensitivity_scale)) {
        int scale_slider = (int)(s_sensitivity_scale * 1000.0f + 0.5f);
        if (scale_slider < 1) {
            scale_slider = 1;
        } else if (scale_slider > 100) {
            scale_slider = 100;
        }
        s_syncing_scale = true;
        lv_slider_set_value(s_scale_slider, scale_slider, LV_ANIM_OFF);
        s_syncing_scale = false;
        lv_label_set_text_fmt(s_scale_value, "0.%03d", scale_slider);
    }

    BleHidMouseStatus status = {0};
    if (ble_hid_mouse_get_status(&status)) {
        air_mouse_set_status(&status);
    }

    lv_timer_t *refresh_timer = lv_timer_create(air_mouse_refresh_timer_cb, 100, NULL);
    if (refresh_timer != NULL) {
        lv_timer_ready(refresh_timer);
    }

    return true;
}

lv_obj_t *air_mouse_app_get_screen(void)
{
    return s_air_mouse_screen;
}

void air_mouse_app_request_close(void)
{
    start_close_to_home_animation();
}

static void air_mouse_set_status(const BleHidMouseStatus *status)
{
    if (status == NULL) {
        return;
    }

    if (s_name_label != NULL) {
        const char *name = (status->device_name != NULL && status->device_name[0] != '\0') ? status->device_name : "--";
        lv_label_set_text_fmt(s_name_label, "Name: %s", name);
    }

    if (s_state_label != NULL) {
        lv_label_set_text_fmt(s_state_label,
                              "State: %s | ADV: %s | Conn: %s",
                              status->enabled ? "ON" : "OFF",
                              status->advertising ? "ON" : "OFF",
                              status->connected ? "YES" : "NO");
    }

    if (s_remote_label != NULL) {
        lv_label_set_text_fmt(s_remote_label,
                              "Remote: %s",
                              status->remote_addr[0] ? status->remote_addr : "--:--:--:--:--:--");
    }

    if (s_toggle_label != NULL) {
        lv_label_set_text_fmt(s_toggle_label,
                              "BLE HID: %s",
                              status->enabled ? "Enabled" : "Disabled");
    }

    if (s_toggle_switch != NULL) {
        s_syncing_switch = true;
        if (status->enabled) {
            lv_obj_add_state(s_toggle_switch, LV_STATE_CHECKED);
        } else {
            lv_obj_clear_state(s_toggle_switch, LV_STATE_CHECKED);
        }
        s_syncing_switch = false;
    }

    s_button_state = status->buttons;
    air_mouse_sync_button_visuals(status->buttons);
}
