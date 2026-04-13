#include "log_app.h"

#include <assert.h>

#include "lvgl.h"

#define SENSOR_HISTORY_SECONDS (5)
#define SENSOR_SAMPLE_PERIOD_MS (100)
#define SENSOR_HISTORY_POINTS ((SENSOR_HISTORY_SECONDS * 1000) / SENSOR_SAMPLE_PERIOD_MS)
#define FLEX_DISPLAY_MIN_Q (0)
#define FLEX_DISPLAY_MAX_Q (10000)
#define FLEX_DISPLAY_Q_FACTOR (100.0f)
#define ACCEL_DISPLAY_MIN (-8000)
#define ACCEL_DISPLAY_MAX (8000)
#define GYRO_DISPLAY_MIN (-100000)
#define GYRO_DISPLAY_MAX (100000)

enum SensorChannelId {
    SENSOR_CH_F1 = 0,
    SENSOR_CH_F2,
    SENSOR_CH_F3,
    SENSOR_CH_F4,
    SENSOR_CH_F5,
    SENSOR_CH_AX,
    SENSOR_CH_AY,
    SENSOR_CH_AZ,
    SENSOR_CH_GX,
    SENSOR_CH_GY,
    SENSOR_CH_GZ,
    SENSOR_CH_COUNT,
};

static lv_obj_t *s_sensor_charts[SENSOR_CH_COUNT] = {0};
static lv_chart_series_t *s_sensor_series[SENSOR_CH_COUNT] = {0};
static lv_obj_t *s_sensor_value_labels[SENSOR_CH_COUNT] = {0};
static lv_obj_t *s_uart_stats_label = NULL;
static uint32_t s_uart_req_sent = 0;
static uint32_t s_uart_rx_frames = 0;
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
    if (s_uart_stats_label == NULL) {
        return;
    }

    uint32_t rate_tenths = 0;
    if (s_uart_req_sent > 0) {
        uint64_t scaled = (uint64_t)s_uart_rx_frames * 1000ULL;
        rate_tenths = (uint32_t)((scaled + (s_uart_req_sent / 2)) / s_uart_req_sent);
    }

    int32_t imu_hz_x10 = (int32_t)(s_sample_frequency_hz * 10.0f);
    if (imu_hz_x10 < 0) {
        imu_hz_x10 = 0;
    }
    int32_t imu_hz_i = imu_hz_x10 / 10;
    int32_t imu_hz_f = imu_hz_x10 % 10;

    if (s_has_temperature) {
        int32_t temp_x10 = (int32_t)(s_qmi_temperature_c * 10.0f);
        bool temp_negative = (temp_x10 < 0);
        int32_t temp_abs_x10 = temp_negative ? -temp_x10 : temp_x10;
        int32_t temp_i = temp_abs_x10 / 10;
        int32_t temp_f = temp_abs_x10 % 10;

        lv_label_set_text_fmt(s_uart_stats_label,
                              "sent=%lu\nrx=%lu\nrate=%lu.%01lu%%\nimu=%ld.%01ldHz\ntemp=%s%ld.%01ldC",
                              (unsigned long)s_uart_req_sent,
                              (unsigned long)s_uart_rx_frames,
                              (unsigned long)(rate_tenths / 10),
                              (unsigned long)(rate_tenths % 10),
                              (long)imu_hz_i,
                              (long)imu_hz_f,
                              temp_negative ? "-" : "",
                              (long)temp_i,
                              (long)temp_f);
    } else {
        lv_label_set_text_fmt(s_uart_stats_label,
                              "sent=%lu\nrx=%lu\nrate=%lu.%01lu%%\nimu=%ld.%01ldHz\ntemp=--",
                              (unsigned long)s_uart_req_sent,
                              (unsigned long)s_uart_rx_frames,
                              (unsigned long)(rate_tenths / 10),
                              (unsigned long)(rate_tenths % 10),
                              (long)imu_hz_i,
                              (long)imu_hz_f);
    }
}

static void sensor_value_label_update(enum SensorChannelId channel, int32_t value)
{
    if (channel < 0 || channel >= SENSOR_CH_COUNT) {
        return;
    }

    lv_obj_t *value_label = s_sensor_value_labels[channel];
    if (value_label == NULL) {
        return;
    }

    if (channel <= SENSOR_CH_F5) {
        int32_t int_part = value / 100;
        int32_t frac_part = value % 100;
        if (frac_part < 0) {
            frac_part = -frac_part;
        }
        lv_label_set_text_fmt(value_label, "%ld.%02ld", (long)int_part, (long)frac_part);
    } else {
        int32_t integer = value / 100;
        int32_t fraction = value % 100;
        if (fraction < 0) {
            fraction = -fraction;
        }
        lv_label_set_text_fmt(value_label, "%ld.%02ld", (long)integer, (long)fraction);
    }
}

static void sensor_chart_push_value(enum SensorChannelId channel, int32_t value)
{
    if (channel < 0 || channel >= SENSOR_CH_COUNT) {
        return;
    }

    if (s_sensor_charts[channel] == NULL || s_sensor_series[channel] == NULL) {
        return;
    }

    lv_chart_set_next_value(s_sensor_charts[channel], s_sensor_series[channel], value);
    lv_chart_refresh(s_sensor_charts[channel]);
    sensor_value_label_update(channel, value);
}

static void create_sensor_chart_box(lv_obj_t *parent,
                                    enum SensorChannelId channel,
                                    const char *title,
                                    int x,
                                    int y,
                                    int width,
                                    int height,
                                    int y_min,
                                    int y_max)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_set_pos(box, x, y);
    lv_obj_set_size(box, width, height);
    lv_obj_set_style_bg_color(box, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(box, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(box, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(box, 6, LV_PART_MAIN);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *label = lv_label_create(box);
    lv_label_set_text(label, title);
    lv_obj_set_style_text_color(label, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(label, LV_ALIGN_TOP_LEFT, 4, 0);

    lv_obj_t *value_label = lv_label_create(box);
    lv_label_set_text(value_label, "--");
    lv_obj_set_style_text_color(value_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(value_label, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_align(value_label, LV_ALIGN_TOP_RIGHT, -4, 0);

    lv_obj_t *chart = lv_chart_create(box);
    lv_obj_set_pos(chart, 2, 16);
    lv_obj_set_size(chart, width - 6, height - 20);
    lv_obj_set_style_bg_opa(chart, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(chart, 0, LV_PART_MAIN);
    lv_chart_set_type(chart, LV_CHART_TYPE_LINE);
    lv_chart_set_update_mode(chart, LV_CHART_UPDATE_MODE_SHIFT);
    lv_chart_set_point_count(chart, SENSOR_HISTORY_POINTS);
    lv_chart_set_div_line_count(chart, 0, 0);
    lv_chart_set_range(chart, LV_CHART_AXIS_PRIMARY_Y, y_min, y_max);
    lv_obj_set_style_line_width(chart, 1, LV_PART_ITEMS);
    lv_obj_set_style_size(chart, 0, LV_PART_INDICATOR);

    lv_chart_series_t *series = lv_chart_add_series(chart, lv_color_white(), LV_CHART_AXIS_PRIMARY_Y);
    for (int i = 0; i < SENSOR_HISTORY_POINTS; ++i) {
        lv_chart_set_next_value(chart, series, 0);
    }

    s_sensor_charts[channel] = chart;
    s_sensor_series[channel] = series;
    s_sensor_value_labels[channel] = value_label;
}

static lv_obj_t *create_uart_stats_box(lv_obj_t *parent, int x, int y, int width, int height)
{
    lv_obj_t *box = lv_obj_create(parent);
    lv_obj_set_pos(box, x, y);
    lv_obj_set_size(box, width, height);
    lv_obj_set_style_bg_color(box, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(box, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(box, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(box, 6, LV_PART_MAIN);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *value_label = lv_label_create(box);
    lv_label_set_text(value_label, "sent=--\nrx=--\nrate=--\nimu=--\ntemp=--");
    lv_obj_set_style_text_color(value_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(value_label, &lv_font_montserrat_10, LV_PART_MAIN);
    lv_obj_set_style_text_align(value_label, LV_TEXT_ALIGN_LEFT, LV_PART_MAIN);
    lv_obj_set_style_pad_top(value_label, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(value_label, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_left(value_label, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_right(value_label, 0, LV_PART_MAIN);
    lv_obj_set_style_text_line_space(value_label, 0, LV_PART_MAIN);
    lv_label_set_long_mode(value_label, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(value_label, width - 8);
    lv_obj_align(value_label, LV_ALIGN_TOP_LEFT, 0, 0);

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
    lv_label_set_text(log_title, "Sensor Charts (5s)");
    lv_obj_set_style_text_color(log_title, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(log_title, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(log_title, LV_ALIGN_TOP_LEFT, 12, 12);

    lv_obj_add_flag(s_log_screen, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(s_log_screen, log_screen_gesture_cb, LV_EVENT_GESTURE, NULL);

    const int box_w = 112;
    const int box_h = 84;
    const int gap_x = 8;
    const int gap_y = 8;
    const int start_x = 8;
    const int start_y = 40;

    s_uart_stats_label = create_uart_stats_box(s_log_screen,
                                               start_x + (box_w + gap_x) * 2,
                                               start_y + (box_h + gap_y) * 1,
                                               box_w,
                                               box_h);
    create_sensor_chart_box(s_log_screen, SENSOR_CH_F1, "F1", start_x + (box_w + gap_x) * 0, start_y + (box_h + gap_y) * 0, box_w, box_h, FLEX_DISPLAY_MIN_Q, FLEX_DISPLAY_MAX_Q);
    create_sensor_chart_box(s_log_screen, SENSOR_CH_F2, "F2", start_x + (box_w + gap_x) * 1, start_y + (box_h + gap_y) * 0, box_w, box_h, FLEX_DISPLAY_MIN_Q, FLEX_DISPLAY_MAX_Q);
    create_sensor_chart_box(s_log_screen, SENSOR_CH_F3, "F3", start_x + (box_w + gap_x) * 2, start_y + (box_h + gap_y) * 0, box_w, box_h, FLEX_DISPLAY_MIN_Q, FLEX_DISPLAY_MAX_Q);
   
    create_sensor_chart_box(s_log_screen, SENSOR_CH_F4, "F4", start_x + (box_w + gap_x) * 0, start_y + (box_h + gap_y) * 1, box_w, box_h, FLEX_DISPLAY_MIN_Q, FLEX_DISPLAY_MAX_Q);
    create_sensor_chart_box(s_log_screen, SENSOR_CH_F5, "F5", start_x + (box_w + gap_x) * 1, start_y + (box_h + gap_y) * 1, box_w, box_h, FLEX_DISPLAY_MIN_Q, FLEX_DISPLAY_MAX_Q);
    
    create_sensor_chart_box(s_log_screen, SENSOR_CH_AY, "AY", start_x + (box_w + gap_x) * 0, start_y + (box_h + gap_y) * 2, box_w, box_h, ACCEL_DISPLAY_MIN, ACCEL_DISPLAY_MAX);
    create_sensor_chart_box(s_log_screen, SENSOR_CH_AZ, "AZ", start_x + (box_w + gap_x) * 1, start_y + (box_h + gap_y) * 2, box_w, box_h, ACCEL_DISPLAY_MIN, ACCEL_DISPLAY_MAX);
    create_sensor_chart_box(s_log_screen, SENSOR_CH_AX, "AX", start_x + (box_w + gap_x) * 2, start_y + (box_h + gap_y) * 2, box_w, box_h, ACCEL_DISPLAY_MIN, ACCEL_DISPLAY_MAX);

    create_sensor_chart_box(s_log_screen, SENSOR_CH_GY, "GY", start_x + (box_w + gap_x) * 0, start_y + (box_h + gap_y) * 3, box_w, box_h, GYRO_DISPLAY_MIN, GYRO_DISPLAY_MAX);
    create_sensor_chart_box(s_log_screen, SENSOR_CH_GZ, "GZ", start_x + (box_w + gap_x) * 1, start_y + (box_h + gap_y) * 3, box_w, box_h, GYRO_DISPLAY_MIN, GYRO_DISPLAY_MAX);
    create_sensor_chart_box(s_log_screen, SENSOR_CH_GX, "GX", start_x + (box_w + gap_x) * 2, start_y + (box_h + gap_y) * 3, box_w, box_h, GYRO_DISPLAY_MIN, GYRO_DISPLAY_MAX);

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
    lv_label_set_text(app_name, "LOG APP\nSensor Log");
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

void log_app_set_flex_values(const float *values, size_t count)
{
    if (values == NULL || count < 5) {
        return;
    }

    sensor_chart_push_value(SENSOR_CH_F1, clamp_i32((int32_t)(values[0] * FLEX_DISPLAY_Q_FACTOR), FLEX_DISPLAY_MIN_Q, FLEX_DISPLAY_MAX_Q));
    sensor_chart_push_value(SENSOR_CH_F2, clamp_i32((int32_t)(values[1] * FLEX_DISPLAY_Q_FACTOR), FLEX_DISPLAY_MIN_Q, FLEX_DISPLAY_MAX_Q));
    sensor_chart_push_value(SENSOR_CH_F3, clamp_i32((int32_t)(values[2] * FLEX_DISPLAY_Q_FACTOR), FLEX_DISPLAY_MIN_Q, FLEX_DISPLAY_MAX_Q));
    sensor_chart_push_value(SENSOR_CH_F4, clamp_i32((int32_t)(values[3] * FLEX_DISPLAY_Q_FACTOR), FLEX_DISPLAY_MIN_Q, FLEX_DISPLAY_MAX_Q));
    sensor_chart_push_value(SENSOR_CH_F5, clamp_i32((int32_t)(values[4] * FLEX_DISPLAY_Q_FACTOR), FLEX_DISPLAY_MIN_Q, FLEX_DISPLAY_MAX_Q));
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

    int32_t ax_q = clamp_i32((int32_t)(ax * 100.0f), ACCEL_DISPLAY_MIN, ACCEL_DISPLAY_MAX);
    int32_t ay_q = clamp_i32((int32_t)(ay * 100.0f), ACCEL_DISPLAY_MIN, ACCEL_DISPLAY_MAX);
    int32_t az_q = clamp_i32((int32_t)(az * 100.0f), ACCEL_DISPLAY_MIN, ACCEL_DISPLAY_MAX);
    int32_t gx_q = clamp_i32((int32_t)(gx * 100.0f), GYRO_DISPLAY_MIN, GYRO_DISPLAY_MAX);
    int32_t gy_q = clamp_i32((int32_t)(gy * 100.0f), GYRO_DISPLAY_MIN, GYRO_DISPLAY_MAX);
    int32_t gz_q = clamp_i32((int32_t)(gz * 100.0f), GYRO_DISPLAY_MIN, GYRO_DISPLAY_MAX);

    sensor_chart_push_value(SENSOR_CH_AX, ax_q);
    sensor_chart_push_value(SENSOR_CH_AY, ay_q);
    sensor_chart_push_value(SENSOR_CH_AZ, az_q);
    sensor_chart_push_value(SENSOR_CH_GX, gx_q);
    sensor_chart_push_value(SENSOR_CH_GY, gy_q);
    sensor_chart_push_value(SENSOR_CH_GZ, gz_q);
}
