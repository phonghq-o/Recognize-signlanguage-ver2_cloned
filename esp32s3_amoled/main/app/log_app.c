#include "log_app.h"

#include <assert.h>

#include "lvgl.h"

#define FLEX_UI_SENSOR_COUNT (5)
#define FLEX_LINK_TIMEOUT_MS (1000U)

static lv_obj_t *s_flex_bars[FLEX_UI_SENSOR_COUNT] = {0};
static lv_obj_t *s_flex_percent_labels[FLEX_UI_SENSOR_COUNT] = {0};
static lv_obj_t *s_flex_raw_labels[FLEX_UI_SENSOR_COUNT] = {0};
static lv_obj_t *s_connection_badge = NULL;
static lv_obj_t *s_connection_label = NULL;
static lv_obj_t *s_uart_stats_label = NULL;
static uint32_t s_uart_req_sent = 0;
static uint32_t s_uart_rx_frames = 0;
static uint32_t s_last_observed_rx_frames = 0;
static uint32_t s_last_rx_progress_ms = 0;
static float s_sample_frequency_hz = 0.0f;
static float s_qmi_temperature_c = 0.0f;
static bool s_has_temperature = false;
static uint32_t s_sample_window_start_ms = 0;
static uint32_t s_sample_window_count = 0;

static lv_obj_t *s_home_screen = NULL;
static lv_obj_t *s_log_screen = NULL;
static lv_obj_t *s_log_app_icon = NULL;
static bool s_log_transitioning = false;
static lv_timer_t *s_log_open_timer = NULL;
static lv_obj_t *s_close_overlay = NULL;
static bool s_close_anim_running = false;
static lv_timer_t *s_close_anim_timeout_timer = NULL;
static int16_t s_log_icon_x = 12;
static int16_t s_log_icon_y = 66;
static int16_t s_log_icon_w = 168;
static int16_t s_log_icon_h = 72;
static int16_t s_screen_w = 0;
static int16_t s_screen_h = 0;

static void log_app_open_timer_cb(lv_timer_t *t);
static void log_icon_anim_set_zoom(void *obj, int32_t value);
static void close_anim_set_x(void *obj, int32_t value);
static void close_anim_set_y(void *obj, int32_t value);
static void close_anim_set_w(void *obj, int32_t value);
static void close_anim_set_h(void *obj, int32_t value);
static void close_anim_cleanup(lv_anim_t *a);
static void close_anim_timeout_cb(lv_timer_t *t);
static void start_close_to_home_animation(void);

static int32_t clamp_i32(int32_t value, int32_t min_value, int32_t max_value)
{
    if (value < min_value) {
        return min_value;
    }
    if (value > max_value) {
        return max_value;
    }
    return value;
}

static void update_info_box_label(void)
{
    if (s_uart_stats_label == NULL || s_connection_badge == NULL || s_connection_label == NULL) {
        return;
    }

    const uint32_t now_ms = lv_tick_get();
    if (s_uart_rx_frames != s_last_observed_rx_frames) {
        s_last_observed_rx_frames = s_uart_rx_frames;
        s_last_rx_progress_ms = now_ms;
    }

    const bool connected = s_uart_rx_frames > 0 &&
                           (uint32_t)(now_ms - s_last_rx_progress_ms) <= FLEX_LINK_TIMEOUT_MS;
    const lv_color_t status_color = connected ? lv_color_hex(0x34C759) : lv_color_hex(0xFF453A);
    lv_obj_set_style_bg_color(s_connection_badge, status_color, LV_PART_MAIN);
    lv_label_set_text(s_connection_label, connected ? "C3 LINK LIVE" : "NO SENSOR DATA");

    uint32_t rate_tenths = 0;
    if (s_uart_req_sent > 0) {
        uint64_t scaled = (uint64_t)s_uart_rx_frames * 1000ULL;
        rate_tenths = (uint32_t)((scaled + (s_uart_req_sent / 2)) / s_uart_req_sent);
        if (rate_tenths > 1000U) {
            rate_tenths = 1000U;
        }
    }

    const int32_t imu_hz_x10 = clamp_i32((int32_t)(s_sample_frequency_hz * 10.0f), 0, 9999);
    if (s_has_temperature) {
        const int32_t temp_x10 = (int32_t)(s_qmi_temperature_c * 10.0f);
        const bool temp_negative = temp_x10 < 0;
        const int32_t temp_abs_x10 = temp_negative ? -temp_x10 : temp_x10;
        lv_label_set_text_fmt(s_uart_stats_label,
                              "UART 500k  RX %lu/%lu  %lu.%01lu%%\n"
                              "S3 RX41 / TX42   IMU %ld.%01ldHz  %s%ld.%01ldC",
                              (unsigned long)s_uart_rx_frames,
                              (unsigned long)s_uart_req_sent,
                              (unsigned long)(rate_tenths / 10),
                              (unsigned long)(rate_tenths % 10),
                              (long)(imu_hz_x10 / 10),
                              (long)(imu_hz_x10 % 10),
                              temp_negative ? "-" : "",
                              (long)(temp_abs_x10 / 10),
                              (long)(temp_abs_x10 % 10));
    } else {
        lv_label_set_text_fmt(s_uart_stats_label,
                              "UART 500k  RX %lu/%lu  %lu.%01lu%%\n"
                              "S3 RX41 / TX42   IMU --",
                              (unsigned long)s_uart_rx_frames,
                              (unsigned long)s_uart_req_sent,
                              (unsigned long)(rate_tenths / 10),
                              (unsigned long)(rate_tenths % 10));
    }
}

static void create_flex_sensor_card(lv_obj_t *parent, size_t index, int y)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_pos(card, 12, y);
    lv_obj_set_size(card, 344, 52);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x111214), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(card, lv_color_hex(0x303238), LV_PART_MAIN);
    lv_obj_set_style_border_width(card, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(card, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(card, 0, LV_PART_MAIN);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *name_label = lv_label_create(card);
    lv_label_set_text_fmt(name_label, "F%u", (unsigned)(index + 1));
    lv_obj_set_style_text_color(name_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(name_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_pos(name_label, 10, 7);

    s_flex_percent_labels[index] = lv_label_create(card);
    lv_label_set_text(s_flex_percent_labels[index], "--.-%");
    lv_obj_set_style_text_color(s_flex_percent_labels[index], lv_color_hex(0x64D2FF), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_flex_percent_labels[index], &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_pos(s_flex_percent_labels[index], 50, 7);

    s_flex_raw_labels[index] = lv_label_create(card);
    lv_label_set_text(s_flex_raw_labels[index], "RAW ----");
    lv_obj_set_style_text_color(s_flex_raw_labels[index], lv_color_hex(0xA9ABB3), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_flex_raw_labels[index], &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_align(s_flex_raw_labels[index], LV_ALIGN_TOP_RIGHT, -10, 8);

    s_flex_bars[index] = lv_bar_create(card);
    lv_obj_set_pos(s_flex_bars[index], 50, 31);
    lv_obj_set_size(s_flex_bars[index], 282, 10);
    lv_bar_set_range(s_flex_bars[index], 0, 1000);
    lv_bar_set_value(s_flex_bars[index], 0, LV_ANIM_OFF);
    lv_obj_set_style_radius(s_flex_bars[index], 5, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_flex_bars[index], lv_color_hex(0x292B30), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_flex_bars[index], LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(s_flex_bars[index], 5, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_flex_bars[index], lv_color_hex(0x64D2FF), LV_PART_INDICATOR);
}

static lv_obj_t *create_uart_stats_box(lv_obj_t *parent)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_set_pos(box, 12, 358);
    lv_obj_set_size(box, 344, 76);
    lv_obj_set_style_bg_color(box, lv_color_hex(0x111214), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(box, lv_color_hex(0x303238), LV_PART_MAIN);
    lv_obj_set_style_border_width(box, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(box, 10, LV_PART_MAIN);
    lv_obj_set_style_pad_all(box, 0, LV_PART_MAIN);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(box);
    lv_label_set_text(title, "LINK DETAILS");
    lv_obj_set_style_text_color(title, lv_color_hex(0xA9ABB3), LV_PART_MAIN);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_10, LV_PART_MAIN);
    lv_obj_set_pos(title, 10, 7);

    lv_obj_t *value_label = lv_label_create(box);
    lv_label_set_text(value_label, "UART 500k  RX --/--  --.-%\nS3 RX41 / TX42   IMU --");
    lv_obj_set_style_text_color(value_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(value_label, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_style_text_line_space(value_label, 4, LV_PART_MAIN);
    lv_obj_set_pos(value_label, 10, 27);
    return value_label;
}

static void log_icon_anim_set_zoom(void *obj, int32_t value)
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

    if (s_log_transitioning) {
        s_log_transitioning = false;
        if (s_log_open_timer != NULL) {
            lv_timer_del(s_log_open_timer);
            s_log_open_timer = NULL;
        }
        if (s_log_app_icon != NULL) {
            lv_anim_del(s_log_app_icon, log_icon_anim_set_zoom);
            lv_obj_set_style_transform_zoom(s_log_app_icon, 256, LV_PART_MAIN);
        }
    }

    if (s_close_overlay != NULL) {
        lv_obj_del(s_close_overlay);
        s_close_overlay = NULL;
    }

    s_close_anim_running = true;
    lv_scr_load(s_home_screen);

    int16_t target_x = s_log_icon_x;
    int16_t target_y = s_log_icon_y;
    int16_t target_w = s_log_icon_w;
    int16_t target_h = s_log_icon_h;
    if (s_log_app_icon != NULL) {
        lv_obj_update_layout(s_home_screen);
        lv_area_t icon_area = {};
        lv_obj_get_coords(s_log_app_icon, &icon_area);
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

static void log_app_open_timer_cb(lv_timer_t *t)
{
    if (t == s_log_open_timer) {
        s_log_open_timer = NULL;
    }

    if (s_log_app_icon != NULL) {
        lv_obj_set_style_transform_zoom(s_log_app_icon, 256, LV_PART_MAIN);
    }

    if (s_close_anim_running) {
        s_log_transitioning = false;
        return;
    }

    if (s_log_screen != NULL) {
        lv_scr_load(s_log_screen);
    }

    s_log_transitioning = false;
}

static void log_screen_gesture_cb(lv_event_t *e)
{
    (void)e;
    start_close_to_home_animation();
}

static void open_log_app_event_cb(lv_event_t *e)
{
    (void)e;
    if (s_log_screen == NULL || s_log_app_icon == NULL || s_log_transitioning || s_close_anim_running) {
        return;
    }

    s_log_transitioning = true;

    lv_anim_t anim_w;
    lv_anim_init(&anim_w);
    lv_anim_set_var(&anim_w, s_log_app_icon);
    lv_anim_set_values(&anim_w, 256, 360);
    lv_anim_set_time(&anim_w, 50);
    lv_anim_set_exec_cb(&anim_w, log_icon_anim_set_zoom);
    lv_anim_start(&anim_w);

    if (s_log_open_timer != NULL) {
        lv_timer_del(s_log_open_timer);
        s_log_open_timer = NULL;
    }

    s_log_open_timer = lv_timer_create_basic();
    lv_timer_set_repeat_count(s_log_open_timer, 1);
    lv_timer_set_period(s_log_open_timer, 50);
    lv_timer_set_cb(s_log_open_timer, log_app_open_timer_cb);
}

bool log_app_create(lv_obj_t *home_screen, lv_obj_t *log_screen, const LogAppConfig *cfg)
{
    if (home_screen == NULL || log_screen == NULL || cfg == NULL) {
        return false;
    }

    s_home_screen = home_screen;
    s_log_screen = log_screen;
    s_screen_w = cfg->screen_w;
    s_screen_h = cfg->screen_h;

    lv_obj_t *log_title = lv_label_create(s_log_screen);
    lv_label_set_text(log_title, "FLEX");
    lv_obj_set_style_text_color(log_title, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(log_title, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(log_title, LV_ALIGN_TOP_LEFT, 12, 12);

    lv_obj_t *subtitle = lv_label_create(s_log_screen);
    lv_label_set_text(subtitle, "Live sensor diagnostics");
    lv_obj_set_style_text_color(subtitle, lv_color_hex(0xA9ABB3), LV_PART_MAIN);
    lv_obj_set_style_text_font(subtitle, &lv_font_montserrat_10, LV_PART_MAIN);
    lv_obj_set_pos(subtitle, 12, 37);

    s_connection_badge = lv_obj_create(s_log_screen);
    lv_obj_set_size(s_connection_badge, 116, 24);
    lv_obj_set_pos(s_connection_badge, 240, 31);
    lv_obj_set_style_bg_color(s_connection_badge, lv_color_hex(0xFF453A), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_connection_badge, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_connection_badge, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(s_connection_badge, 12, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_connection_badge, 0, LV_PART_MAIN);
    lv_obj_clear_flag(s_connection_badge, LV_OBJ_FLAG_SCROLLABLE);

    s_connection_label = lv_label_create(s_connection_badge);
    lv_label_set_text(s_connection_label, "NO SENSOR DATA");
    lv_obj_set_style_text_color(s_connection_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_connection_label, &lv_font_montserrat_10, LV_PART_MAIN);
    lv_obj_center(s_connection_label);

    lv_obj_add_flag(s_log_screen, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(s_log_screen, log_screen_gesture_cb, LV_EVENT_GESTURE, NULL);

    for (size_t i = 0; i < FLEX_UI_SENSOR_COUNT; ++i) {
        create_flex_sensor_card(s_log_screen, i, 64 + (int)i * 57);
    }
    s_uart_stats_label = create_uart_stats_box(s_log_screen);

    s_log_app_icon = lv_obj_create(s_home_screen);
    lv_obj_set_size(s_log_app_icon, 168, 72);
    lv_obj_align(s_log_app_icon, LV_ALIGN_TOP_LEFT, 12, 66);
    lv_obj_set_style_bg_color(s_log_app_icon, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_log_app_icon, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_log_app_icon, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_log_app_icon, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(s_log_app_icon, 8, LV_PART_MAIN);
    lv_obj_add_flag(s_log_app_icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_log_app_icon, open_log_app_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_transform_zoom(s_log_app_icon, 256, LV_PART_MAIN);
    s_log_icon_x = lv_obj_get_x(s_log_app_icon);
    s_log_icon_y = lv_obj_get_y(s_log_app_icon);
    s_log_icon_w = lv_obj_get_width(s_log_app_icon);
    s_log_icon_h = lv_obj_get_height(s_log_app_icon);

    lv_obj_t *app_name = lv_label_create(s_log_app_icon);
    lv_label_set_text(app_name, "FLEX SENSORS\nLive diagnostics");
    lv_obj_set_style_text_color(app_name, lv_color_white(), LV_PART_MAIN);
    lv_obj_center(app_name);

    return true;
}

lv_obj_t *log_app_get_screen(void)
{
    return s_log_screen;
}

void log_app_request_close(void)
{
    start_close_to_home_animation();
}

void log_app_set_flex_values(const uint16_t *raw_values, const float *normalized_values, size_t count)
{
    if (raw_values == NULL || normalized_values == NULL || count < FLEX_UI_SENSOR_COUNT) {
        return;
    }

    for (size_t i = 0; i < FLEX_UI_SENSOR_COUNT; ++i) {
        const int32_t percent_x10 = clamp_i32((int32_t)(normalized_values[i] * 10.0f + 0.5f), 0, 1000);
        if (s_flex_bars[i] != NULL) {
            lv_bar_set_value(s_flex_bars[i], percent_x10, LV_ANIM_OFF);
        }
        if (s_flex_percent_labels[i] != NULL) {
            lv_label_set_text_fmt(s_flex_percent_labels[i],
                                  "%ld.%01ld%%",
                                  (long)(percent_x10 / 10),
                                  (long)(percent_x10 % 10));
        }
        if (s_flex_raw_labels[i] != NULL) {
            lv_label_set_text_fmt(s_flex_raw_labels[i], "RAW %u", (unsigned)raw_values[i]);
        }
    }
}

void log_app_set_flex_uart_stats(uint32_t req_sent, uint32_t rx_frames)
{
    s_uart_req_sent = req_sent;
    s_uart_rx_frames = rx_frames;
    update_info_box_label();
}

void log_app_set_imu_values(float ax,
                            float ay,
                            float az,
                            float gx,
                            float gy,
                            float gz,
                            float temperature_c,
                            bool data_ready)
{
    if (!data_ready) {
        return;
    }

    uint32_t now_ms = lv_tick_get();
    if (s_sample_window_start_ms == 0) {
        s_sample_window_start_ms = now_ms;
        s_sample_window_count = 0;
    }

    ++s_sample_window_count;
    uint32_t elapsed_ms = now_ms - s_sample_window_start_ms;
    if (elapsed_ms >= 10000U) {
        s_sample_frequency_hz = ((float)s_sample_window_count * 1000.0f) / (float)elapsed_ms;
        s_sample_window_start_ms = now_ms;
        s_sample_window_count = 0;
    }

    s_qmi_temperature_c = temperature_c;
    s_has_temperature = true;
    update_info_box_label();

    (void)ax;
    (void)ay;
    (void)az;
    (void)gx;
    (void)gy;
    (void)gz;
}
