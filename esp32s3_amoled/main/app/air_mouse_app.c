#include "air_mouse_app.h"

#include <stdio.h>

#include "services_ble_gatt.h"
#include "services_ble_mode.h"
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
static bool s_syncing_switch = false;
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
static void air_mouse_scroll_event_cb(lv_event_t *e);
static void icon_anim_set_zoom(void *obj, int32_t value);
static void close_anim_set_x(void *obj, int32_t value);
static void close_anim_set_y(void *obj, int32_t value);
static void close_anim_set_w(void *obj, int32_t value);
static void close_anim_set_h(void *obj, int32_t value);
static void close_anim_cleanup(lv_anim_t *a);
static void close_anim_timeout_cb(lv_timer_t *t);
static void start_close_to_home_animation(void);
static void air_mouse_set_status(const BleHidMouseStatus *status);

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
    } else if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        s_button_state &= (uint8_t)(~mask);
        ESP_LOGI(TAG, "LCD: button release mask=0x%02X", (unsigned)mask);
        ble_hid_mouse_set_buttons(s_button_state);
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
    lv_obj_set_size(s_toggle_switch, 96, 54);
    lv_obj_align(s_toggle_switch, LV_ALIGN_TOP_RIGHT, -10, 86);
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

    lv_obj_t *buttons_label = lv_label_create(info_box);
    lv_label_set_text(buttons_label, "Buttons");
    lv_obj_set_style_text_color(buttons_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(buttons_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(buttons_label, LV_ALIGN_TOP_LEFT, 8, 150);

    s_left_btn = lv_btn_create(info_box);
    lv_obj_set_size(s_left_btn, 120, 48);
    lv_obj_align(s_left_btn, LV_ALIGN_TOP_LEFT, 8, 176);
    lv_obj_set_style_bg_color(s_left_btn, lv_color_black(), LV_PART_MAIN);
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
    lv_obj_align(s_right_btn, LV_ALIGN_TOP_LEFT, 140, 176);
    lv_obj_set_style_bg_color(s_right_btn, lv_color_black(), LV_PART_MAIN);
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

    lv_obj_t *scroll_label = lv_label_create(info_box);
    lv_label_set_text(scroll_label, "Scroll");
    lv_obj_set_style_text_color(scroll_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(scroll_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(scroll_label, LV_ALIGN_TOP_RIGHT, -12, 150);

    s_scroll_slider = lv_slider_create(info_box);
    lv_slider_set_range(s_scroll_slider, -10, 10);
    lv_slider_set_value(s_scroll_slider, 0, LV_ANIM_OFF);
    lv_obj_set_size(s_scroll_slider, 32, 120);
    lv_obj_align(s_scroll_slider, LV_ALIGN_TOP_RIGHT, -16, 176);
    lv_obj_set_style_bg_color(s_scroll_slider, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_border_color(s_scroll_slider, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_scroll_slider, 2, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_scroll_slider, lv_color_white(), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_scroll_slider, LV_OPA_30, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_scroll_slider, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s_scroll_slider, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_add_event_cb(s_scroll_slider, air_mouse_scroll_event_cb, LV_EVENT_RELEASED, NULL);

    BleHidMouseStatus status = {0};
    if (ble_hid_mouse_get_status(&status)) {
        air_mouse_set_status(&status);
    }

    lv_timer_t *refresh_timer = lv_timer_create(air_mouse_refresh_timer_cb, 1000, NULL);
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
}
