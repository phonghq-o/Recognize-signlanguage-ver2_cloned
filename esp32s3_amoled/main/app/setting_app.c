#include "setting_app.h"

#include <assert.h>

#include "drivers_pcf85063.h"
#if CONFIG_AURA_PROFILE_ASSISTIVE_CORE
#include "services_wifi.h"
#endif

static lv_obj_t *s_home_screen = NULL;
static lv_obj_t *s_setting_screen = NULL;
static lv_obj_t *s_setting_app_icon = NULL;
static bool s_setting_transitioning = false;
static lv_timer_t *s_setting_open_timer = NULL;
static lv_obj_t *s_close_overlay = NULL;
static bool s_close_anim_running = false;
static lv_timer_t *s_close_anim_timeout_timer = NULL;
static int16_t s_icon_x = 12;
static int16_t s_icon_y = 150;
static int16_t s_icon_w = 168;
static int16_t s_icon_h = 72;
static int16_t s_screen_w = 0;
static int16_t s_screen_h = 0;
static lv_obj_t *s_hour_roller = NULL;
static lv_obj_t *s_minute_roller = NULL;
static lv_obj_t *s_day_roller = NULL;
static lv_obj_t *s_month_roller = NULL;
static lv_obj_t *s_year_roller = NULL;
static lv_obj_t *s_status_label = NULL;
static lv_obj_t *s_time_label = NULL;
static lv_timer_t *s_time_timer = NULL;
static bool s_block_save = false;
static lv_timer_t *s_block_timer = NULL;
static lv_obj_t *s_save_btn = NULL;

static void setting_open_timer_cb(lv_timer_t *t);
static void setting_icon_anim_set_zoom(void *obj, int32_t value);
static void setting_open_event_cb(lv_event_t *e);
static void setting_apply_event_cb(lv_event_t *e);
#if CONFIG_AURA_PROFILE_ASSISTIVE_CORE
static void wifi_reconnect_event_cb(lv_event_t *e);
static void wifi_setup_event_cb(lv_event_t *e);
static void wifi_forget_event_cb(lv_event_t *e);
#endif
static void setting_time_timer_cb(lv_timer_t *t);
static void setting_block_timer_cb(lv_timer_t *t);
static void close_anim_set_x(void *obj, int32_t value);
static void close_anim_set_y(void *obj, int32_t value);
static void close_anim_set_w(void *obj, int32_t value);
static void close_anim_set_h(void *obj, int32_t value);
static void close_anim_cleanup(lv_anim_t *a);
static void close_anim_timeout_cb(lv_timer_t *t);
static void start_close_to_home_animation(void);
static void setting_sync_rollers_from_rtc(void);

#if CONFIG_AURA_PROFILE_ASSISTIVE_CORE
static void wifi_reconnect_event_cb(lv_event_t *e)
{
    (void)e;
    wifi_service_set_enabled(true);
    const bool started = wifi_service_reconnect();
    if (!started) {
        wifi_service_start_provisioning();
    }
    if (s_status_label != NULL) {
        lv_label_set_text(s_status_label, started ? "Wi-Fi reconnecting" : "Wi-Fi setup started");
    }
}

static void wifi_setup_event_cb(lv_event_t *e)
{
    (void)e;
    wifi_service_start_provisioning();
    if (s_status_label != NULL) {
        lv_label_set_text(s_status_label, "Join the AURA-SETUP network");
    }
}

static void wifi_forget_event_cb(lv_event_t *e)
{
    (void)e;
    wifi_service_forget_network();
    if (s_status_label != NULL) {
        lv_label_set_text(s_status_label, "Network forgotten; setup started");
    }
}
#endif

static const char *hour_options(void)
{
    return "00\n01\n02\n03\n04\n05\n06\n07\n08\n09\n"
           "10\n11\n12\n13\n14\n15\n16\n17\n18\n19\n"
           "20\n21\n22\n23";
}

static const char *minute_options(void)
{
    return "00\n01\n02\n03\n04\n05\n06\n07\n08\n09\n"
           "10\n11\n12\n13\n14\n15\n16\n17\n18\n19\n"
           "20\n21\n22\n23\n24\n25\n26\n27\n28\n29\n"
           "30\n31\n32\n33\n34\n35\n36\n37\n38\n39\n"
           "40\n41\n42\n43\n44\n45\n46\n47\n48\n49\n"
           "50\n51\n52\n53\n54\n55\n56\n57\n58\n59";
}

static const char *day_options(void)
{
    return "01\n02\n03\n04\n05\n06\n07\n08\n09\n10\n"
           "11\n12\n13\n14\n15\n16\n17\n18\n19\n20\n"
           "21\n22\n23\n24\n25\n26\n27\n28\n29\n30\n"
           "31";
}

static const char *month_options(void)
{
    return "01\n02\n03\n04\n05\n06\n07\n08\n09\n10\n11\n12";
}

static const char *year_options(void)
{
    return "2000\n2001\n2002\n2003\n2004\n2005\n2006\n2007\n2008\n2009\n"
           "2010\n2011\n2012\n2013\n2014\n2015\n2016\n2017\n2018\n2019\n"
           "2020\n2021\n2022\n2023\n2024\n2025\n2026\n2027\n2028\n2029\n"
           "2030\n2031\n2032\n2033\n2034\n2035\n2036\n2037\n2038\n2039\n"
           "2040\n2041\n2042\n2043\n2044\n2045\n2046\n2047\n2048\n2049\n"
           "2050\n2051\n2052\n2053\n2054\n2055\n2056\n2057\n2058\n2059\n"
           "2060\n2061\n2062\n2063\n2064\n2065\n2066\n2067\n2068\n2069\n"
           "2070\n2071\n2072\n2073\n2074\n2075\n2076\n2077\n2078\n2079\n"
           "2080\n2081\n2082\n2083\n2084\n2085\n2086\n2087\n2088\n2089\n"
           "2090\n2091\n2092\n2093\n2094\n2095\n2096\n2097\n2098\n2099";
}

static void setting_icon_anim_set_zoom(void *obj, int32_t value)
{
    lv_obj_set_style_transform_zoom((lv_obj_t *)obj, (lv_coord_t)value, LV_PART_MAIN);
}

static void setting_sync_rollers_from_rtc(void)
{
    if (s_hour_roller == NULL || s_minute_roller == NULL || s_day_roller == NULL ||
        s_month_roller == NULL || s_year_roller == NULL) {
        return;
    }

    RtcDateTime now = {};
    if (rtc_driver_get_time(&now)) {
        lv_roller_set_selected(s_hour_roller, now.hour, LV_ANIM_OFF);
        lv_roller_set_selected(s_minute_roller, now.minute, LV_ANIM_OFF);
        if (now.day > 0 && now.day <= 31) {
            lv_roller_set_selected(s_day_roller, now.day - 1, LV_ANIM_OFF);
        }
        if (now.month > 0 && now.month <= 12) {
            lv_roller_set_selected(s_month_roller, now.month - 1, LV_ANIM_OFF);
        }
        if (now.year >= 2000 && now.year <= 2099) {
            lv_roller_set_selected(s_year_roller, now.year - 2000, LV_ANIM_OFF);
        }
    } else {
        lv_roller_set_selected(s_hour_roller, 0, LV_ANIM_OFF);
        lv_roller_set_selected(s_minute_roller, 0, LV_ANIM_OFF);
        lv_roller_set_selected(s_day_roller, 0, LV_ANIM_OFF);
        lv_roller_set_selected(s_month_roller, 0, LV_ANIM_OFF);
        lv_roller_set_selected(s_year_roller, 0, LV_ANIM_OFF);
    }

    if (s_time_label != NULL) {
        setting_time_timer_cb(NULL);
    }
}

static void setting_open_event_cb(lv_event_t *e)
{
    (void)e;
    if (s_setting_screen == NULL || s_setting_app_icon == NULL || s_setting_transitioning || s_close_anim_running) {
        return;
    }

    setting_sync_rollers_from_rtc();

    s_setting_transitioning = true;

    lv_anim_t anim_w;
    lv_anim_init(&anim_w);
    lv_anim_set_var(&anim_w, s_setting_app_icon);
    lv_anim_set_values(&anim_w, 256, 360);
    lv_anim_set_time(&anim_w, 50);
    lv_anim_set_exec_cb(&anim_w, setting_icon_anim_set_zoom);
    lv_anim_start(&anim_w);

    if (s_setting_open_timer != NULL) {
        lv_timer_del(s_setting_open_timer);
        s_setting_open_timer = NULL;
    }

    s_setting_open_timer = lv_timer_create_basic();
    lv_timer_set_repeat_count(s_setting_open_timer, 1);
    lv_timer_set_period(s_setting_open_timer, 50);
    lv_timer_set_cb(s_setting_open_timer, setting_open_timer_cb);
}

static void setting_open_timer_cb(lv_timer_t *t)
{
    if (t == s_setting_open_timer) {
        s_setting_open_timer = NULL;
    }

    if (s_setting_app_icon != NULL) {
        lv_obj_set_style_transform_zoom(s_setting_app_icon, 256, LV_PART_MAIN);
    }

    if (s_close_anim_running) {
        s_setting_transitioning = false;
        return;
    }

    if (s_setting_screen != NULL) {
        lv_scr_load(s_setting_screen);
    }

    s_setting_transitioning = false;
}

static void setting_apply_event_cb(lv_event_t *e)
{
    (void)e;
    if (s_block_save) {
        return;
    }
    if (s_hour_roller == NULL || s_minute_roller == NULL || s_day_roller == NULL ||
        s_month_roller == NULL || s_year_roller == NULL) {
        return;
    }

    RtcDateTime now = {};
    if (!rtc_driver_get_time(&now)) {
        if (s_status_label != NULL) {
            lv_label_set_text(s_status_label, "RTC read failed");
        }
        return;
    }

    uint16_t hour = (uint16_t)lv_roller_get_selected(s_hour_roller);
    uint16_t minute = (uint16_t)lv_roller_get_selected(s_minute_roller);
    uint16_t day = (uint16_t)lv_roller_get_selected(s_day_roller) + 1;
    uint16_t month = (uint16_t)lv_roller_get_selected(s_month_roller) + 1;
    uint16_t year = (uint16_t)lv_roller_get_selected(s_year_roller) + 2000;

    now.hour = (uint8_t)hour;
    now.minute = (uint8_t)minute;
    now.day = (uint8_t)day;
    now.month = (uint8_t)month;
    now.year = (uint16_t)year;

    if (!rtc_driver_set_time(&now)) {
        if (s_status_label != NULL) {
            lv_label_set_text(s_status_label, "RTC set failed");
        }
        return;
    }

    if (s_status_label != NULL) {
        lv_label_set_text_fmt(s_status_label,
                      "Saved: %02u:%02u %02u/%02u/%04u",
                      (unsigned)hour,
                      (unsigned)minute,
                      (unsigned)day,
                      (unsigned)month,
                      (unsigned)year);
    }
}

static void setting_time_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (s_time_label == NULL) {
        return;
    }

    RtcDateTime now = {};
    if (!rtc_driver_get_time(&now)) {
        lv_label_set_text(s_time_label, "--:--:-- --/--/----");
        return;
    }

    lv_label_set_text_fmt(s_time_label,
                          "%02u:%02u:%02u  %02u/%02u/%04u",
                          (unsigned)now.hour,
                          (unsigned)now.minute,
                          (unsigned)now.second,
                          (unsigned)now.day,
                          (unsigned)now.month,
                          (unsigned)now.year);
}

static void setting_block_timer_cb(lv_timer_t *t)
{
    (void)t;
    s_block_save = false;
    if (s_save_btn != NULL) {
        lv_obj_add_flag(s_save_btn, LV_OBJ_FLAG_CLICKABLE);
    }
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

    if (s_setting_transitioning) {
        s_setting_transitioning = false;
        if (s_setting_open_timer != NULL) {
            lv_timer_del(s_setting_open_timer);
            s_setting_open_timer = NULL;
        }
        if (s_setting_app_icon != NULL) {
            lv_anim_del(s_setting_app_icon, setting_icon_anim_set_zoom);
            lv_obj_set_style_transform_zoom(s_setting_app_icon, 256, LV_PART_MAIN);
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
    if (s_setting_app_icon != NULL) {
        lv_obj_update_layout(s_home_screen);
        lv_area_t icon_area = {};
        lv_obj_get_coords(s_setting_app_icon, &icon_area);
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

bool setting_app_create(lv_obj_t *home_screen, lv_obj_t *setting_screen, const SettingAppConfig *cfg)
{
    if (home_screen == NULL || setting_screen == NULL || cfg == NULL) {
        return false;
    }

    s_home_screen = home_screen;
    s_setting_screen = setting_screen;
    s_screen_w = cfg->screen_w;
    s_screen_h = cfg->screen_h;

    lv_obj_t *time_box = lv_obj_create(s_setting_screen);
    lv_obj_set_style_bg_opa(time_box, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(time_box, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(time_box, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(time_box, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(time_box, 10, LV_PART_MAIN);
    lv_obj_set_size(time_box, s_screen_w - 24, 70);
    lv_obj_align(time_box, LV_ALIGN_TOP_MID, 0, 50);

    s_time_label = lv_label_create(time_box);
    lv_label_set_text(s_time_label, "--:--:-- --/--/----");
    lv_label_set_long_mode(s_time_label, LV_LABEL_LONG_CLIP);
    lv_obj_set_style_text_color(s_time_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_time_label, &lv_font_montserrat_16, LV_PART_MAIN);
    lv_obj_set_style_text_align(s_time_label, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_transform_zoom(s_time_label, 450, LV_PART_MAIN);
    lv_obj_set_width(s_time_label, s_screen_w - 100);
    lv_obj_align(s_time_label, LV_ALIGN_CENTER, 0, 0);

    if (s_time_timer == NULL) {
        s_time_timer = lv_timer_create(setting_time_timer_cb, 1000, NULL);
    }

#if CONFIG_AURA_PROFILE_ASSISTIVE_CORE
    lv_obj_t *wifi_row = lv_obj_create(s_setting_screen);
    lv_obj_set_pos(wifi_row, 12, 130);
    lv_obj_set_size(wifi_row, s_screen_w - 24, 44);
    lv_obj_set_style_bg_opa(wifi_row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(wifi_row, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(wifi_row, 0, LV_PART_MAIN);
    lv_obj_set_flex_flow(wifi_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(wifi_row,
                          LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(wifi_row, LV_OBJ_FLAG_SCROLLABLE);

    const char *wifi_actions[] = {"Reconnect", "Setup", "Forget"};
    lv_event_cb_t wifi_callbacks[] = {
        wifi_reconnect_event_cb,
        wifi_setup_event_cb,
        wifi_forget_event_cb,
    };
    for (size_t i = 0; i < 3; ++i) {
        lv_obj_t *button = lv_btn_create(wifi_row);
        lv_obj_set_size(button, 104, 36);
        lv_obj_set_style_radius(button, 8, LV_PART_MAIN);
        lv_obj_add_event_cb(button, wifi_callbacks[i], LV_EVENT_CLICKED, NULL);
        lv_obj_t *label = lv_label_create(button);
        lv_label_set_text(label, wifi_actions[i]);
        lv_obj_set_style_text_font(label, &lv_font_montserrat_12, LV_PART_MAIN);
        lv_obj_center(label);
    }
#else
    lv_obj_t *profile_label = lv_label_create(s_setting_screen);
    lv_label_set_text(profile_label, "Offline Gesture + BLE");
    lv_obj_set_style_text_color(profile_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(profile_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(profile_label, LV_ALIGN_TOP_MID, 0, 142);
#endif

    int16_t row_shift = (int16_t)(s_screen_h / 5);
    int16_t row_label_y = (int16_t)(s_screen_h - 170 - row_shift);
    int16_t row_roller_y = (int16_t)(s_screen_h - 150 - row_shift);
    int16_t x = 12;
    int16_t gap = 6;
    int16_t w_small = 60;
    int16_t w_year = 80;

    lv_obj_t *hour_label = lv_label_create(s_setting_screen);
    lv_label_set_text(hour_label, "H");
    lv_obj_set_style_text_color(hour_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_pos(hour_label, x, row_label_y);

    s_hour_roller = lv_roller_create(s_setting_screen);
    lv_roller_set_options(s_hour_roller, hour_options(), LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(s_hour_roller, 5);
    lv_roller_set_visible_row_count(s_hour_roller, 3);
    lv_obj_set_width(s_hour_roller, w_small);
    lv_obj_set_pos(s_hour_roller, x, row_roller_y);

    x = (int16_t)(x + w_small + gap);
    lv_obj_t *minute_label = lv_label_create(s_setting_screen);
    lv_label_set_text(minute_label, "M");
    lv_obj_set_style_text_color(minute_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_pos(minute_label, x, row_label_y);

    s_minute_roller = lv_roller_create(s_setting_screen);
    lv_roller_set_options(s_minute_roller, minute_options(), LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(s_minute_roller, 3);
    lv_obj_set_width(s_minute_roller, w_small);
    lv_obj_set_pos(s_minute_roller, x, row_roller_y);

    x = (int16_t)(x + w_small + gap);
    lv_obj_t *day_label = lv_label_create(s_setting_screen);
    lv_label_set_text(day_label, "D");
    lv_obj_set_style_text_color(day_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_pos(day_label, x, row_label_y);

    s_day_roller = lv_roller_create(s_setting_screen);
    lv_roller_set_options(s_day_roller, day_options(), LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(s_day_roller, 3);
    lv_obj_set_width(s_day_roller, w_small);
    lv_obj_set_pos(s_day_roller, x, row_roller_y);

    x = (int16_t)(x + w_small + gap);
    lv_obj_t *month_label = lv_label_create(s_setting_screen);
    lv_label_set_text(month_label, "MO");
    lv_obj_set_style_text_color(month_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_pos(month_label, x, row_label_y);

    s_month_roller = lv_roller_create(s_setting_screen);
    lv_roller_set_options(s_month_roller, month_options(), LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(s_month_roller, 3);
    lv_obj_set_width(s_month_roller, w_small);
    lv_obj_set_pos(s_month_roller, x, row_roller_y);

    x = (int16_t)(x + w_small + gap);
    lv_obj_t *year_label = lv_label_create(s_setting_screen);
    lv_label_set_text(year_label, "Y");
    lv_obj_set_style_text_color(year_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_pos(year_label, x, row_label_y);

    s_year_roller = lv_roller_create(s_setting_screen);
    lv_roller_set_options(s_year_roller, year_options(), LV_ROLLER_MODE_NORMAL);
    lv_roller_set_visible_row_count(s_year_roller, 3);
    lv_obj_set_width(s_year_roller, w_year);
    lv_obj_set_pos(s_year_roller, x, row_roller_y);

    setting_sync_rollers_from_rtc();

    s_save_btn = lv_btn_create(s_setting_screen);
    lv_obj_set_size(s_save_btn, 100, 40);
    lv_obj_align(s_save_btn, LV_ALIGN_BOTTOM_RIGHT, -10, -80);
    lv_obj_add_event_cb(s_save_btn, setting_apply_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *apply_label = lv_label_create(s_save_btn);
    lv_label_set_text(apply_label, "Save");
    lv_obj_center(apply_label);

    s_status_label = lv_label_create(s_setting_screen);
    lv_label_set_text(s_status_label, "");
    lv_obj_set_style_text_color(s_status_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(s_status_label, LV_ALIGN_BOTTOM_LEFT, 12, -16);

    s_setting_app_icon = lv_obj_create(s_home_screen);
    lv_obj_set_size(s_setting_app_icon, 168, 72);
    lv_obj_align(s_setting_app_icon, LV_ALIGN_TOP_LEFT, 12, 150);
    lv_obj_set_style_bg_color(s_setting_app_icon, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_setting_app_icon, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_setting_app_icon, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_setting_app_icon, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(s_setting_app_icon, 8, LV_PART_MAIN);
    lv_obj_add_flag(s_setting_app_icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_setting_app_icon, setting_open_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_transform_zoom(s_setting_app_icon, 256, LV_PART_MAIN);

    lv_obj_update_layout(s_home_screen);
    lv_area_t icon_area = {};
    lv_obj_get_coords(s_setting_app_icon, &icon_area);
    s_icon_x = icon_area.x1;
    s_icon_y = icon_area.y1;
    s_icon_w = (int16_t)(icon_area.x2 - icon_area.x1 + 1);
    s_icon_h = (int16_t)(icon_area.y2 - icon_area.y1 + 1);

    lv_obj_t *app_name = lv_label_create(s_setting_app_icon);
    lv_label_set_text(app_name, "SETTING\nRTC Time");
    lv_obj_set_style_text_color(app_name, lv_color_white(), LV_PART_MAIN);
    lv_obj_center(app_name);

    (void)cfg;
    return true;
}

lv_obj_t *setting_app_get_screen(void)
{
    return s_setting_screen;
}

void setting_app_request_close(void)
{
    start_close_to_home_animation();
}

void setting_app_block_save(uint32_t duration_ms)
{
    s_block_save = true;
    if (s_save_btn != NULL) {
        lv_obj_clear_flag(s_save_btn, LV_OBJ_FLAG_CLICKABLE);
    }
    if (s_block_timer == NULL) {
        s_block_timer = lv_timer_create(setting_block_timer_cb, duration_ms, NULL);
        return;
    }

    lv_timer_set_period(s_block_timer, duration_ms);
    lv_timer_reset(s_block_timer);
}
