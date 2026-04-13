#include "ble_app.h"

#include <stdio.h>

#include "esp_log.h"
#include "services_ble_mode.h"

static const char *TAG = "BLE_APP";

static lv_obj_t *s_home_screen = NULL;
static lv_obj_t *s_ble_screen = NULL;
static lv_obj_t *s_ble_app_icon = NULL;
static lv_obj_t *s_ble_name_label = NULL;
static lv_obj_t *s_ble_state_label = NULL;
static lv_obj_t *s_ble_uuid_label = NULL;
static lv_obj_t *s_ble_local_addr_label = NULL;
static lv_obj_t *s_ble_remote_addr_label = NULL;
static lv_obj_t *s_ble_switch = NULL;
static lv_obj_t *s_ble_toggle_label = NULL;
static bool s_syncing_switch = false;
static bool s_ble_transitioning = false;
static lv_timer_t *s_ble_open_timer = NULL;
static lv_obj_t *s_close_overlay = NULL;
static bool s_close_anim_running = false;
static lv_timer_t *s_close_anim_timeout_timer = NULL;
static int16_t s_icon_x = 12;
static int16_t s_icon_y = 234;
static int16_t s_icon_w = 168;
static int16_t s_icon_h = 72;
static int16_t s_screen_w = 0;
static int16_t s_screen_h = 0;

static void ble_open_event_cb(lv_event_t *e);
static void ble_open_timer_cb(lv_timer_t *t);
static void ble_refresh_timer_cb(lv_timer_t *t);
static void ble_toggle_adv_event_cb(lv_event_t *e);
static void ble_icon_anim_set_zoom(void *obj, int32_t value);
static void close_anim_set_x(void *obj, int32_t value);
static void close_anim_set_y(void *obj, int32_t value);
static void close_anim_set_w(void *obj, int32_t value);
static void close_anim_set_h(void *obj, int32_t value);
static void close_anim_cleanup(lv_anim_t *a);
static void close_anim_timeout_cb(lv_timer_t *t);
static void start_close_to_home_animation(void);

static void ble_open_event_cb(lv_event_t *e)
{
    (void)e;
    if (s_ble_screen == NULL || s_ble_app_icon == NULL || s_ble_transitioning || s_close_anim_running) {
        return;
    }

    s_ble_transitioning = true;

    lv_anim_t anim_w;
    lv_anim_init(&anim_w);
    lv_anim_set_var(&anim_w, s_ble_app_icon);
    lv_anim_set_values(&anim_w, 256, 360);
    lv_anim_set_time(&anim_w, 50);
    lv_anim_set_exec_cb(&anim_w, ble_icon_anim_set_zoom);
    lv_anim_start(&anim_w);

    if (s_ble_open_timer != NULL) {
        lv_timer_del(s_ble_open_timer);
        s_ble_open_timer = NULL;
    }

    s_ble_open_timer = lv_timer_create_basic();
    lv_timer_set_repeat_count(s_ble_open_timer, 1);
    lv_timer_set_period(s_ble_open_timer, 50);
    lv_timer_set_cb(s_ble_open_timer, ble_open_timer_cb);
}

static void ble_open_timer_cb(lv_timer_t *t)
{
    if (t == s_ble_open_timer) {
        s_ble_open_timer = NULL;
    }

    if (s_ble_app_icon != NULL) {
        lv_obj_set_style_transform_zoom(s_ble_app_icon, 256, LV_PART_MAIN);
    }

    if (s_close_anim_running) {
        s_ble_transitioning = false;
        return;
    }

    if (s_ble_screen != NULL) {
        lv_scr_load(s_ble_screen);
    }

    s_ble_transitioning = false;
}

static void ble_icon_anim_set_zoom(void *obj, int32_t value)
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

    if (s_ble_transitioning) {
        s_ble_transitioning = false;
        if (s_ble_open_timer != NULL) {
            lv_timer_del(s_ble_open_timer);
            s_ble_open_timer = NULL;
        }
        if (s_ble_app_icon != NULL) {
            lv_anim_del(s_ble_app_icon, ble_icon_anim_set_zoom);
            lv_obj_set_style_transform_zoom(s_ble_app_icon, 256, LV_PART_MAIN);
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
    if (s_ble_app_icon != NULL) {
        lv_obj_update_layout(s_home_screen);
        lv_area_t icon_area = {};
        lv_obj_get_coords(s_ble_app_icon, &icon_area);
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

static void ble_refresh_timer_cb(lv_timer_t *t)
{
    (void)t;
    BleGattStatus status = {0};
    if (ble_gatt_service_get_status(&status)) {
        ble_app_set_status(&status);
    }
}

static void ble_toggle_adv_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (s_syncing_switch || s_ble_switch == NULL) {
        return;
    }

    if (code != LV_EVENT_VALUE_CHANGED) {
        return;
    }

    BleGattStatus status = {0};
    if (!ble_gatt_service_get_status(&status)) {
        return;
    }

    bool next_enabled = lv_obj_has_state(s_ble_switch, LV_STATE_CHECKED);
    ESP_LOGI(TAG, "LCD: toggle BLE GATT %s", next_enabled ? "ON" : "OFF");
    bool ok = false;
    if (next_enabled) {
        ok = ble_mode_switch_to_gatt();
    } else {
        ok = ble_gatt_service_set_enabled(false);
    }

    if (ok) {
        BleGattStatus refreshed = {0};
        if (ble_gatt_service_get_status(&refreshed)) {
            ble_app_set_status(&refreshed);
        }
    }
}

bool ble_app_create(lv_obj_t *home_screen, lv_obj_t *ble_screen, const BleAppConfig *cfg)
{
    if (home_screen == NULL || ble_screen == NULL || cfg == NULL) {
        return false;
    }

    s_home_screen = home_screen;
    s_ble_screen = ble_screen;
    s_screen_w = cfg->screen_w;
    s_screen_h = cfg->screen_h;

    s_ble_app_icon = lv_obj_create(s_home_screen);
    lv_obj_set_size(s_ble_app_icon, 168, 72);
    lv_obj_align(s_ble_app_icon, LV_ALIGN_TOP_LEFT, 12, 234);
    lv_obj_set_style_bg_color(s_ble_app_icon, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_ble_app_icon, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_ble_app_icon, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_ble_app_icon, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(s_ble_app_icon, 8, LV_PART_MAIN);
    lv_obj_add_flag(s_ble_app_icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_ble_app_icon, ble_open_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_transform_zoom(s_ble_app_icon, 256, LV_PART_MAIN);

    lv_obj_update_layout(s_home_screen);
    lv_area_t icon_area = {};
    lv_obj_get_coords(s_ble_app_icon, &icon_area);
    s_icon_x = icon_area.x1;
    s_icon_y = icon_area.y1;
    s_icon_w = (int16_t)(icon_area.x2 - icon_area.x1 + 1);
    s_icon_h = (int16_t)(icon_area.y2 - icon_area.y1 + 1);

    lv_obj_t *icon_title = lv_label_create(s_ble_app_icon);
    lv_label_set_text(icon_title, "BLE APP\nGATT Server");
    lv_obj_set_style_text_color(icon_title, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(icon_title, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_center(icon_title);

    lv_obj_t *title = lv_label_create(s_ble_screen);
    lv_label_set_text(title, "BLE APP");
    lv_obj_set_style_text_color(title, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 12, 12);

    lv_obj_t *info_box = lv_obj_create(s_ble_screen);
    lv_obj_set_pos(info_box, 12, 54);
    lv_obj_set_size(info_box, cfg->screen_w - 24, cfg->screen_h - 66);
    lv_obj_set_style_bg_color(info_box, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(info_box, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(info_box, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(info_box, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(info_box, 6, LV_PART_MAIN);
    lv_obj_clear_flag(info_box, LV_OBJ_FLAG_SCROLLABLE);

    s_ble_name_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_ble_name_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_ble_name_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(s_ble_name_label, LV_ALIGN_TOP_LEFT, 8, 8);

    s_ble_state_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_ble_state_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_ble_state_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(s_ble_state_label, LV_ALIGN_TOP_LEFT, 8, 40);

    s_ble_uuid_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_ble_uuid_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_ble_uuid_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(s_ble_uuid_label, LV_ALIGN_TOP_LEFT, 8, 82);

    s_ble_local_addr_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_ble_local_addr_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_ble_local_addr_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(s_ble_local_addr_label, LV_ALIGN_TOP_LEFT, 8, 130);

    s_ble_remote_addr_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_ble_remote_addr_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_ble_remote_addr_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(s_ble_remote_addr_label, LV_ALIGN_TOP_LEFT, 8, 156);

    s_ble_toggle_label = lv_label_create(info_box);
    lv_label_set_text(s_ble_toggle_label, "BLE: --");
    lv_obj_set_style_text_color(s_ble_toggle_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_ble_toggle_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(s_ble_toggle_label, LV_ALIGN_TOP_LEFT, 8, 196);

    s_ble_switch = lv_switch_create(info_box);
    lv_obj_set_size(s_ble_switch, 96, 54);
    lv_obj_align(s_ble_switch, LV_ALIGN_TOP_RIGHT, -10, 184);
    lv_obj_set_style_bg_color(s_ble_switch, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_ble_switch, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_ble_switch, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_ble_switch, 2, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_ble_switch, lv_color_white(), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_ble_switch, LV_OPA_30, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_ble_switch, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_bg_opa(s_ble_switch, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_move_foreground(s_ble_switch);
    lv_obj_add_event_cb(s_ble_switch, ble_toggle_adv_event_cb, LV_EVENT_VALUE_CHANGED, NULL);

    BleGattStatus status = {0};
    if (ble_gatt_service_get_status(&status)) {
        ble_app_set_status(&status);
    }

    lv_timer_t *refresh_timer = lv_timer_create(ble_refresh_timer_cb, 1000, NULL);
    if (refresh_timer != NULL) {
        lv_timer_ready(refresh_timer);
    }

    return true;
}

lv_obj_t *ble_app_get_screen(void)
{
    return s_ble_screen;
}

void ble_app_request_close(void)
{
    start_close_to_home_animation();
}

void ble_app_set_status(const BleGattStatus *status)
{
    if (status == NULL) {
        return;
    }

    if (s_ble_name_label != NULL) {
        lv_label_set_text_fmt(s_ble_name_label, "Name: %s", status->device_name[0] ? status->device_name : "--");
    }

    if (s_ble_state_label != NULL) {
        lv_label_set_text_fmt(s_ble_state_label,
                              "State: %s | BLE: %s\nADV: %s | Conn: %s (id=%u)",
                              status->started ? "ON" : "OFF",
                              status->ble_enabled ? "ON" : "OFF",
                              status->advertising ? "ON" : "OFF",
                              status->connected ? "YES" : "NO",
                              (unsigned)status->conn_id);
    }

    if (s_ble_uuid_label != NULL) {
        lv_label_set_text_fmt(s_ble_uuid_label,
                              "Service UUID: 0x%04X\nChar UUID: 0x%04X | MTU: %u",
                              status->service_uuid,
                              status->characteristic_uuid,
                              (unsigned)status->mtu);
    }

    if (s_ble_local_addr_label != NULL) {
        lv_label_set_text_fmt(s_ble_local_addr_label,
                              "Local MAC: %s",
                              status->local_addr[0] ? status->local_addr : "--:--:--:--:--:--");
    }

    if (s_ble_remote_addr_label != NULL) {
        lv_label_set_text_fmt(s_ble_remote_addr_label,
                              "Remote: %s",
                              status->remote_addr[0] ? status->remote_addr : "--:--:--:--:--:--");
    }

    if (s_ble_toggle_label != NULL) {
        lv_label_set_text_fmt(s_ble_toggle_label,
                              "BLE: %s",
                              status->ble_enabled ? "Enabled" : "Disabled");
    }

    if (s_ble_switch != NULL) {
        s_syncing_switch = true;
        if (status->ble_enabled) {
            lv_obj_add_state(s_ble_switch, LV_STATE_CHECKED);
        } else {
            lv_obj_clear_state(s_ble_switch, LV_STATE_CHECKED);
        }
        s_syncing_switch = false;
    }
}
