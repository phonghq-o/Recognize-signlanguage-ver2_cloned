#include "services_lcd.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2c.h"
#include "driver/spi_master.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "esp_err.h"
#include "esp_log.h"

#include "lvgl.h"
#include "esp_lcd_sh8601.h"
#include "esp_lcd_touch_ft5x06.h"

#include "esp_io_expander_tca9554.h"

static const char *TAG = "example";
static SemaphoreHandle_t lvgl_mux = NULL;
static lv_obj_t *s_home_battery_label = NULL;
static lv_obj_t *s_home_time_label = NULL;
static lv_obj_t *s_log_battery_label = NULL;
static lv_obj_t *s_log_time_label = NULL;
static lv_obj_t *s_home_screen = NULL;
static lv_obj_t *s_log_screen = NULL;
static lv_obj_t *s_log_app_icon = NULL;
static bool s_log_transitioning = false;
static lv_obj_t *s_close_overlay = NULL;
static bool s_close_anim_running = false;
static bool s_touch_active = false;
static int16_t s_touch_start_x = 0;
static int16_t s_touch_start_y = 0;
static int16_t s_touch_last_x = 0;
static int16_t s_touch_last_y = 0;
static int16_t s_log_icon_x = 12;
static int16_t s_log_icon_y = 66;
static int16_t s_log_icon_w = 168;
static int16_t s_log_icon_h = 72;

static void start_close_to_home_animation(void);

static void style_status_label(lv_obj_t *label)
{
    lv_obj_set_style_text_color(label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(label, LV_OPA_60, LV_PART_MAIN);
    lv_obj_set_style_bg_color(label, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_pad_left(label, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_right(label, 8, LV_PART_MAIN);
    lv_obj_set_style_pad_top(label, 4, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(label, 4, LV_PART_MAIN);
}

#define SENSOR_HISTORY_SECONDS (5)
#define SENSOR_SAMPLE_PERIOD_MS (100)
#define SENSOR_HISTORY_POINTS ((SENSOR_HISTORY_SECONDS * 1000) / SENSOR_SAMPLE_PERIOD_MS)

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

#define LCD_HOST SPI2_HOST
#define TOUCH_HOST I2C_NUM_0

#if CONFIG_LV_COLOR_DEPTH == 32
#define LCD_BIT_PER_PIXEL (24)
#elif CONFIG_LV_COLOR_DEPTH == 16
#define LCD_BIT_PER_PIXEL (16)
#endif

#define EXAMPLE_LCD_BK_LIGHT_ON_LEVEL 1
#define EXAMPLE_LCD_BK_LIGHT_OFF_LEVEL !EXAMPLE_LCD_BK_LIGHT_ON_LEVEL
#define EXAMPLE_PIN_NUM_LCD_CS (GPIO_NUM_12)
#define EXAMPLE_PIN_NUM_LCD_PCLK (GPIO_NUM_11)
#define EXAMPLE_PIN_NUM_LCD_DATA0 (GPIO_NUM_4)
#define EXAMPLE_PIN_NUM_LCD_DATA1 (GPIO_NUM_5)
#define EXAMPLE_PIN_NUM_LCD_DATA2 (GPIO_NUM_6)
#define EXAMPLE_PIN_NUM_LCD_DATA3 (GPIO_NUM_7)
#define EXAMPLE_PIN_NUM_LCD_RST (-1)
#define EXAMPLE_PIN_NUM_BK_LIGHT (-1)

#define EXAMPLE_LCD_H_RES 368
#define EXAMPLE_LCD_V_RES 448

#define EXAMPLE_USE_TOUCH 1

#if EXAMPLE_USE_TOUCH
#define EXAMPLE_PIN_NUM_TOUCH_SCL (GPIO_NUM_14)
#define EXAMPLE_PIN_NUM_TOUCH_SDA (GPIO_NUM_15)
#define EXAMPLE_PIN_NUM_TOUCH_RST (-1)
#define EXAMPLE_PIN_NUM_TOUCH_INT (GPIO_NUM_21)

esp_lcd_touch_handle_t tp = NULL;
#endif

#define EXAMPLE_LVGL_BUF_HEIGHT (EXAMPLE_LCD_V_RES / 4)
#define EXAMPLE_LVGL_TICK_PERIOD_MS 2
#define EXAMPLE_LVGL_TASK_MAX_DELAY_MS 500
#define EXAMPLE_LVGL_TASK_MIN_DELAY_MS 1
#define EXAMPLE_LVGL_TASK_STACK_SIZE (4 * 1024)
#define EXAMPLE_LVGL_TASK_PRIORITY 2

static const sh8601_lcd_init_cmd_t lcd_init_cmds[] = {
    {0x11, (uint8_t[]){0x00}, 0, 120},
    {0x44, (uint8_t[]){0x01, 0xD1}, 2, 0},
    {0x35, (uint8_t[]){0x00}, 1, 0},
    {0x53, (uint8_t[]){0x20}, 1, 10},
    {0x2A, (uint8_t[]){0x00, 0x00, 0x01, 0x6F}, 4, 0},
    {0x2B, (uint8_t[]){0x00, 0x00, 0x01, 0xBF}, 4, 0},
    {0x51, (uint8_t[]){0x00}, 1, 10},
    {0x29, (uint8_t[]){0x00}, 0, 10},
    {0x51, (uint8_t[]){0xFF}, 1, 0},
};

static bool example_notify_lvgl_flush_ready(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_io_event_data_t *edata, void *user_ctx)
{
    lv_disp_drv_t *disp_driver = (lv_disp_drv_t *)user_ctx;
    lv_disp_flush_ready(disp_driver);
    return false;
}

static void example_lvgl_flush_cb(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *color_map)
{
    esp_lcd_panel_handle_t panel_handle = (esp_lcd_panel_handle_t)drv->user_data;
    const int offsetx1 = area->x1;
    const int offsetx2 = area->x2;
    const int offsety1 = area->y1;
    const int offsety2 = area->y2;

#if LCD_BIT_PER_PIXEL == 24
    uint8_t *to = (uint8_t *)color_map;
    uint8_t temp = 0;
    uint16_t pixel_num = (offsetx2 - offsetx1 + 1) * (offsety2 - offsety1 + 1);

    temp = color_map[0].ch.blue;
    *to++ = color_map[0].ch.red;
    *to++ = color_map[0].ch.green;
    *to++ = temp;
    for (int i = 1; i < pixel_num; i++)
    {
        *to++ = color_map[i].ch.red;
        *to++ = color_map[i].ch.green;
        *to++ = color_map[i].ch.blue;
    }
#endif

    esp_lcd_panel_draw_bitmap(panel_handle, offsetx1, offsety1, offsetx2 + 1, offsety2 + 1, color_map);
}

static void example_lvgl_update_cb(lv_disp_drv_t *drv)
{
    esp_lcd_panel_handle_t panel_handle = (esp_lcd_panel_handle_t)drv->user_data;

    switch (drv->rotated)
    {
    case LV_DISP_ROT_NONE:
        esp_lcd_panel_swap_xy(panel_handle, false);
        esp_lcd_panel_mirror(panel_handle, true, false);
        break;
    case LV_DISP_ROT_90:
        esp_lcd_panel_swap_xy(panel_handle, true);
        esp_lcd_panel_mirror(panel_handle, true, true);
        break;
    case LV_DISP_ROT_180:
        esp_lcd_panel_swap_xy(panel_handle, false);
        esp_lcd_panel_mirror(panel_handle, false, true);
        break;
    case LV_DISP_ROT_270:
        esp_lcd_panel_swap_xy(panel_handle, true);
        esp_lcd_panel_mirror(panel_handle, false, false);
        break;
    }
}

void example_lvgl_rounder_cb(struct _lv_disp_drv_t *disp_drv, lv_area_t *area)
{
    uint16_t x1 = area->x1;
    uint16_t x2 = area->x2;

    uint16_t y1 = area->y1;
    uint16_t y2 = area->y2;

    area->x1 = (x1 >> 1) << 1;
    area->y1 = (y1 >> 1) << 1;
    area->x2 = ((x2 >> 1) << 1) + 1;
    area->y2 = ((y2 >> 1) << 1) + 1;
}

#if EXAMPLE_USE_TOUCH
static void example_lvgl_touch_cb(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    esp_lcd_touch_handle_t tp_handle = (esp_lcd_touch_handle_t)drv->user_data;
    assert(tp_handle);

    esp_lcd_touch_point_data_t tp_point;
    uint8_t tp_cnt = 0;
    esp_lcd_touch_read_data(tp_handle);
    esp_err_t tp_ret = esp_lcd_touch_get_data(tp_handle, &tp_point, &tp_cnt, 1);
    if (tp_ret == ESP_OK && tp_cnt > 0)
    {
        data->point.x = tp_point.x;
        data->point.y = tp_point.y;
        data->state = LV_INDEV_STATE_PRESSED;

        if (!s_touch_active) {
            s_touch_active = true;
            s_touch_start_x = (int16_t)tp_point.x;
            s_touch_start_y = (int16_t)tp_point.y;
        }

        s_touch_last_x = (int16_t)tp_point.x;
        s_touch_last_y = (int16_t)tp_point.y;
        ESP_LOGD(TAG, "Touch position: %d,%d", tp_point.x, tp_point.y);
    }
    else
    {
        data->state = LV_INDEV_STATE_RELEASED;

        if (s_touch_active) {
            int16_t dx = (int16_t)(s_touch_last_x - s_touch_start_x);
            int16_t dy = (int16_t)(s_touch_last_y - s_touch_start_y);
            if (lv_scr_act() == s_log_screen && dy < -60 && abs(dx) < 120) {
                start_close_to_home_animation();
            }
        }

        s_touch_active = false;
    }
}
#endif

static void example_increase_lvgl_tick(void *arg)
{
    lv_tick_inc(EXAMPLE_LVGL_TICK_PERIOD_MS);
}

static bool example_lvgl_lock(int timeout_ms)
{
    assert(lvgl_mux && "bsp_display_start must be called first");

    const TickType_t timeout_ticks = (timeout_ms == -1) ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    return xSemaphoreTake(lvgl_mux, timeout_ticks) == pdTRUE;
}

static void example_lvgl_unlock(void)
{
    assert(lvgl_mux && "bsp_display_start must be called first");
    xSemaphoreGive(lvgl_mux);
}

static void example_lvgl_port_task(void *arg)
{
    ESP_LOGI(TAG, "Starting LVGL task");
    uint32_t task_delay_ms = EXAMPLE_LVGL_TASK_MAX_DELAY_MS;
    while (1)
    {
        if (example_lvgl_lock(-1))
        {
            task_delay_ms = lv_timer_handler();
            example_lvgl_unlock();
        }
        if (task_delay_ms > EXAMPLE_LVGL_TASK_MAX_DELAY_MS)
        {
            task_delay_ms = EXAMPLE_LVGL_TASK_MAX_DELAY_MS;
        }
        else if (task_delay_ms < EXAMPLE_LVGL_TASK_MIN_DELAY_MS)
        {
            task_delay_ms = EXAMPLE_LVGL_TASK_MIN_DELAY_MS;
        }
        vTaskDelay(pdMS_TO_TICKS(task_delay_ms));
    }
}

static void log_app_open_timer_cb(lv_timer_t *t);
static void log_icon_anim_set_zoom(void *obj, int32_t value);
static void close_anim_set_x(void *obj, int32_t value);
static void close_anim_set_y(void *obj, int32_t value);
static void close_anim_set_w(void *obj, int32_t value);
static void close_anim_set_h(void *obj, int32_t value);
static void close_anim_cleanup(lv_anim_t *a);
static void start_close_to_home_animation(void);

static void log_icon_anim_set_zoom(void *obj, int32_t value)
{
    lv_obj_set_style_transform_zoom((lv_obj_t *)obj, (lv_coord_t)value, LV_PART_MAIN);
}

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
        lv_label_set_text_fmt(value_label, "%ld", (long)value);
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
    if (s_close_overlay != NULL) {
        lv_obj_del(s_close_overlay);
        s_close_overlay = NULL;
    }
    s_close_anim_running = false;
}

static void start_close_to_home_animation(void)
{
    if (s_home_screen == NULL || s_close_anim_running) {
        return;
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
    lv_obj_set_size(s_close_overlay, EXAMPLE_LCD_H_RES, EXAMPLE_LCD_V_RES);

    lv_anim_t anim_x;
    lv_anim_init(&anim_x);
    lv_anim_set_var(&anim_x, s_close_overlay);
    lv_anim_set_values(&anim_x, 0, target_x);
    lv_anim_set_time(&anim_x, 220);
    lv_anim_set_exec_cb(&anim_x, close_anim_set_x);
    lv_anim_start(&anim_x);

    lv_anim_t anim_y;
    lv_anim_init(&anim_y);
    lv_anim_set_var(&anim_y, s_close_overlay);
    lv_anim_set_values(&anim_y, 0, target_y);
    lv_anim_set_time(&anim_y, 220);
    lv_anim_set_exec_cb(&anim_y, close_anim_set_y);
    lv_anim_start(&anim_y);

    lv_anim_t anim_w;
    lv_anim_init(&anim_w);
    lv_anim_set_var(&anim_w, s_close_overlay);
    lv_anim_set_values(&anim_w, EXAMPLE_LCD_H_RES, target_w);
    lv_anim_set_time(&anim_w, 220);
    lv_anim_set_exec_cb(&anim_w, close_anim_set_w);
    lv_anim_start(&anim_w);

    lv_anim_t anim_h;
    lv_anim_init(&anim_h);
    lv_anim_set_var(&anim_h, s_close_overlay);
    lv_anim_set_values(&anim_h, EXAMPLE_LCD_V_RES, target_h);
    lv_anim_set_time(&anim_h, 220);
    lv_anim_set_exec_cb(&anim_h, close_anim_set_h);
    lv_anim_set_deleted_cb(&anim_h, close_anim_cleanup);
    lv_anim_start(&anim_h);
}

static void open_log_app_event_cb(lv_event_t *e)
{
    (void)e;
    if (s_log_screen == NULL || s_log_app_icon == NULL || s_log_transitioning) {
        return;
    }

    s_log_transitioning = true;

    lv_anim_t anim_w;
    lv_anim_init(&anim_w);
    lv_anim_set_var(&anim_w, s_log_app_icon);
    lv_anim_set_values(&anim_w, 256, 360);
    lv_anim_set_time(&anim_w, 220);
    lv_anim_set_exec_cb(&anim_w, log_icon_anim_set_zoom);
    lv_anim_start(&anim_w);

    lv_timer_t *timer = lv_timer_create_basic();
    lv_timer_set_repeat_count(timer, 1);
    lv_timer_set_period(timer, 230);
    lv_timer_set_cb(timer, log_app_open_timer_cb);
}

static void log_app_open_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (s_log_app_icon != NULL) {
        lv_obj_set_style_transform_zoom(s_log_app_icon, 256, LV_PART_MAIN);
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

void lcd_service_set_battery_percent(int percent)
{
    if (lvgl_mux == NULL) {
        return;
    }

    if (!example_lvgl_lock(50)) {
        return;
    }

    if (percent < 0) {
        if (s_home_battery_label != NULL) {
            lv_label_set_text(s_home_battery_label, "BAT: --");
        }
        if (s_log_battery_label != NULL) {
            lv_label_set_text(s_log_battery_label, "BAT: --");
        }
    } else {
        if (s_home_battery_label != NULL) {
            lv_label_set_text_fmt(s_home_battery_label, "BAT: %d%%", percent);
        }
        if (s_log_battery_label != NULL) {
            lv_label_set_text_fmt(s_log_battery_label, "BAT: %d%%", percent);
        }
    }

    example_lvgl_unlock();
}

void lcd_service_set_time(uint8_t hour, uint8_t minute, uint8_t second)
{
    if (lvgl_mux == NULL) {
        return;
    }

    if (!example_lvgl_lock(50)) {
        return;
    }

    if (s_home_time_label != NULL) {
        lv_label_set_text_fmt(s_home_time_label,
                              "%02u:%02u:%02u",
                              (unsigned)hour,
                              (unsigned)minute,
                              (unsigned)second);
    }

    if (s_log_time_label != NULL) {
        lv_label_set_text_fmt(s_log_time_label,
                              "%02u:%02u:%02u",
                              (unsigned)hour,
                              (unsigned)minute,
                              (unsigned)second);
    }

    example_lvgl_unlock();
}

void lcd_service_set_flex_values(const uint16_t *values, size_t count)
{
    if (lvgl_mux == NULL || values == NULL || count < 5) {
        return;
    }

    if (!example_lvgl_lock(50)) {
        return;
    }

    sensor_chart_push_value(SENSOR_CH_F1, clamp_i32((int32_t)values[0], 0, 4095));
    sensor_chart_push_value(SENSOR_CH_F2, clamp_i32((int32_t)values[1], 0, 4095));
    sensor_chart_push_value(SENSOR_CH_F3, clamp_i32((int32_t)values[2], 0, 4095));
    sensor_chart_push_value(SENSOR_CH_F4, clamp_i32((int32_t)values[3], 0, 4095));
    sensor_chart_push_value(SENSOR_CH_F5, clamp_i32((int32_t)values[4], 0, 4095));

    example_lvgl_unlock();
}

void lcd_service_set_imu_values(float ax, float ay, float az, float gx, float gy, float gz, bool data_ready)
{
    if (lvgl_mux == NULL) {
        return;
    }

    if (!example_lvgl_lock(50)) {
        return;
    }

    if (data_ready) {
        int32_t ax_q = clamp_i32((int32_t)(ax * 100.0f), -800, 800);
        int32_t ay_q = clamp_i32((int32_t)(ay * 100.0f), -800, 800);
        int32_t az_q = clamp_i32((int32_t)(az * 100.0f), -800, 800);
        int32_t gx_q = clamp_i32((int32_t)(gx * 100.0f), -10000, 10000);
        int32_t gy_q = clamp_i32((int32_t)(gy * 100.0f), -10000, 10000);
        int32_t gz_q = clamp_i32((int32_t)(gz * 100.0f), -10000, 10000);

        sensor_chart_push_value(SENSOR_CH_AX, ax_q);
        sensor_chart_push_value(SENSOR_CH_AY, ay_q);
        sensor_chart_push_value(SENSOR_CH_AZ, az_q);
        sensor_chart_push_value(SENSOR_CH_GX, gx_q);
        sensor_chart_push_value(SENSOR_CH_GY, gy_q);
        sensor_chart_push_value(SENSOR_CH_GZ, gz_q);
    }

    example_lvgl_unlock();
}

bool lcd_service_start(const LcdServiceConfig *cfg)
{
    (void)cfg;

    esp_log_level_set("lcd_panel.io.i2c", ESP_LOG_NONE);
    esp_log_level_set("FT5x06", ESP_LOG_NONE);
    static lv_disp_draw_buf_t disp_buf;
    static lv_disp_drv_t disp_drv;

    ESP_LOGI(TAG, "Initialize I2C bus");
    const i2c_config_t i2c_conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = EXAMPLE_PIN_NUM_TOUCH_SDA,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_io_num = EXAMPLE_PIN_NUM_TOUCH_SCL,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = 200 * 1000,
    };
    ESP_ERROR_CHECK(i2c_param_config(TOUCH_HOST, &i2c_conf));
    esp_err_t i2c_err = i2c_driver_install(TOUCH_HOST, i2c_conf.mode, 0, 0, 0);
    if (i2c_err == ESP_ERR_INVALID_STATE || i2c_err == ESP_FAIL) {
        ESP_LOGW(TAG, "I2C driver already installed, continue");
    } else if (i2c_err != ESP_OK) {
        ESP_LOGE(TAG, "I2C driver install failed: %s", esp_err_to_name(i2c_err));
        return false;
    }

    esp_io_expander_handle_t io_expander = NULL;
    ESP_ERROR_CHECK(esp_io_expander_new_i2c_tca9554(TOUCH_HOST, ESP_IO_EXPANDER_I2C_TCA9554_ADDRESS_000, &io_expander));

    esp_io_expander_set_dir(io_expander, IO_EXPANDER_PIN_NUM_0 | IO_EXPANDER_PIN_NUM_1 | IO_EXPANDER_PIN_NUM_2, IO_EXPANDER_OUTPUT);
    esp_io_expander_set_level(io_expander, IO_EXPANDER_PIN_NUM_0, 0);
    esp_io_expander_set_level(io_expander, IO_EXPANDER_PIN_NUM_1, 0);
    esp_io_expander_set_level(io_expander, IO_EXPANDER_PIN_NUM_2, 0);
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_io_expander_set_level(io_expander, IO_EXPANDER_PIN_NUM_0, 1);
    esp_io_expander_set_level(io_expander, IO_EXPANDER_PIN_NUM_1, 1);
    esp_io_expander_set_level(io_expander, IO_EXPANDER_PIN_NUM_2, 1);

#if EXAMPLE_PIN_NUM_BK_LIGHT >= 0
    ESP_LOGI(TAG, "Turn off LCD backlight");
    gpio_config_t bk_gpio_config = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = 1ULL << EXAMPLE_PIN_NUM_BK_LIGHT};
    ESP_ERROR_CHECK(gpio_config(&bk_gpio_config));
#endif

    ESP_LOGI(TAG, "Initialize SPI bus");
    const spi_bus_config_t buscfg = SH8601_PANEL_BUS_QSPI_CONFIG(EXAMPLE_PIN_NUM_LCD_PCLK,
                                                                 EXAMPLE_PIN_NUM_LCD_DATA0,
                                                                 EXAMPLE_PIN_NUM_LCD_DATA1,
                                                                 EXAMPLE_PIN_NUM_LCD_DATA2,
                                                                 EXAMPLE_PIN_NUM_LCD_DATA3,
                                                                 EXAMPLE_LCD_H_RES * EXAMPLE_LCD_V_RES * LCD_BIT_PER_PIXEL / 8);
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &buscfg, SPI_DMA_CH_AUTO));

    ESP_LOGI(TAG, "Install panel IO");
    esp_lcd_panel_io_handle_t io_handle = NULL;
    const esp_lcd_panel_io_spi_config_t io_config = SH8601_PANEL_IO_QSPI_CONFIG(EXAMPLE_PIN_NUM_LCD_CS,
                                                                                example_notify_lvgl_flush_ready,
                                                                                &disp_drv);
    sh8601_vendor_config_t vendor_config = {
        .init_cmds = lcd_init_cmds,
        .init_cmds_size = sizeof(lcd_init_cmds) / sizeof(lcd_init_cmds[0]),
        .flags = {
            .use_qspi_interface = 1,
        },
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_config, &io_handle));

    esp_lcd_panel_handle_t panel_handle = NULL;
    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = EXAMPLE_PIN_NUM_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = LCD_BIT_PER_PIXEL,
        .vendor_config = &vendor_config,
    };
    ESP_LOGI(TAG, "Install SH8601 panel driver");
    ESP_ERROR_CHECK(esp_lcd_new_panel_sh8601(io_handle, &panel_config, &panel_handle));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_handle));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel_handle));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_handle, true));

#if EXAMPLE_USE_TOUCH
    esp_lcd_panel_io_handle_t tp_io_handle = NULL;
    const esp_lcd_panel_io_i2c_config_t tp_io_config = ESP_LCD_TOUCH_IO_I2C_FT5x06_CONFIG();
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c((esp_lcd_i2c_bus_handle_t)TOUCH_HOST, &tp_io_config, &tp_io_handle));

    const esp_lcd_touch_config_t tp_cfg = {
        .x_max = EXAMPLE_LCD_H_RES,
        .y_max = EXAMPLE_LCD_V_RES,
        .rst_gpio_num = EXAMPLE_PIN_NUM_TOUCH_RST,
        .int_gpio_num = EXAMPLE_PIN_NUM_TOUCH_INT,
        .levels = {
            .reset = 0,
            .interrupt = 0,
        },
        .flags = {
            .swap_xy = 0,
            .mirror_x = 0,
            .mirror_y = 0,
        },
    };

    ESP_LOGI(TAG, "Initialize touch controller");
    ESP_ERROR_CHECK(esp_lcd_touch_new_i2c_ft5x06(tp_io_handle, &tp_cfg, &tp));
#endif

#if EXAMPLE_PIN_NUM_BK_LIGHT >= 0
    ESP_LOGI(TAG, "Turn on LCD backlight");
    gpio_set_level(EXAMPLE_PIN_NUM_BK_LIGHT, EXAMPLE_LCD_BK_LIGHT_ON_LEVEL);
#endif

    ESP_LOGI(TAG, "Initialize LVGL library");
    lv_init();
    lv_color_t *buf1 = heap_caps_malloc(EXAMPLE_LCD_H_RES * EXAMPLE_LVGL_BUF_HEIGHT * sizeof(lv_color_t), MALLOC_CAP_DMA);
    assert(buf1);
    lv_color_t *buf2 = heap_caps_malloc(EXAMPLE_LCD_H_RES * EXAMPLE_LVGL_BUF_HEIGHT * sizeof(lv_color_t), MALLOC_CAP_DMA);
    assert(buf2);
    lv_disp_draw_buf_init(&disp_buf, buf1, buf2, EXAMPLE_LCD_H_RES * EXAMPLE_LVGL_BUF_HEIGHT);

    ESP_LOGI(TAG, "Register display driver to LVGL");
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = EXAMPLE_LCD_H_RES;
    disp_drv.ver_res = EXAMPLE_LCD_V_RES;
    disp_drv.flush_cb = example_lvgl_flush_cb;
    disp_drv.rounder_cb = example_lvgl_rounder_cb;
    disp_drv.drv_update_cb = example_lvgl_update_cb;
    disp_drv.draw_buf = &disp_buf;
    disp_drv.user_data = panel_handle;
    lv_disp_t *disp = lv_disp_drv_register(&disp_drv);

    ESP_LOGI(TAG, "Install LVGL tick timer");
    const esp_timer_create_args_t lvgl_tick_timer_args = {
        .callback = &example_increase_lvgl_tick,
        .name = "lvgl_tick"};
    esp_timer_handle_t lvgl_tick_timer = NULL;
    ESP_ERROR_CHECK(esp_timer_create(&lvgl_tick_timer_args, &lvgl_tick_timer));
    ESP_ERROR_CHECK(esp_timer_start_periodic(lvgl_tick_timer, EXAMPLE_LVGL_TICK_PERIOD_MS * 1000));

#if EXAMPLE_USE_TOUCH
    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.disp = disp;
    indev_drv.read_cb = example_lvgl_touch_cb;
    indev_drv.user_data = tp;
    lv_indev_drv_register(&indev_drv);
#endif

    lvgl_mux = xSemaphoreCreateMutex();
    assert(lvgl_mux);
    xTaskCreate(example_lvgl_port_task, "LVGL", EXAMPLE_LVGL_TASK_STACK_SIZE, NULL, EXAMPLE_LVGL_TASK_PRIORITY, NULL);

    ESP_LOGI(TAG, "Create main screen UI");
    if (example_lvgl_lock(-1))
    {
        s_home_screen = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(s_home_screen, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_home_screen, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_clear_flag(s_home_screen, LV_OBJ_FLAG_SCROLLABLE);

        s_log_screen = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(s_log_screen, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_log_screen, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_clear_flag(s_log_screen, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *title = lv_label_create(s_home_screen);
        lv_label_set_text(title, "MAIN");
        lv_obj_set_style_text_color(title, lv_color_white(), LV_PART_MAIN);
        lv_obj_set_style_text_font(title, &lv_font_montserrat_16, LV_PART_MAIN);
        lv_obj_align(title, LV_ALIGN_TOP_LEFT, 12, 12);

        lv_obj_t *apps_title = lv_label_create(s_home_screen);
        lv_label_set_text(apps_title, "Apps");
        lv_obj_set_style_text_color(apps_title, lv_color_white(), LV_PART_MAIN);
        lv_obj_align(apps_title, LV_ALIGN_TOP_LEFT, 12, 44);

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

        create_sensor_chart_box(s_log_screen, SENSOR_CH_F1, "F1", start_x + (box_w + gap_x) * 0, start_y + (box_h + gap_y) * 0, box_w, box_h, 0, 4095);
        create_sensor_chart_box(s_log_screen, SENSOR_CH_F2, "F2", start_x + (box_w + gap_x) * 1, start_y + (box_h + gap_y) * 0, box_w, box_h, 0, 4095);
        create_sensor_chart_box(s_log_screen, SENSOR_CH_F3, "F3", start_x + (box_w + gap_x) * 2, start_y + (box_h + gap_y) * 0, box_w, box_h, 0, 4095);

        create_sensor_chart_box(s_log_screen, SENSOR_CH_F4, "F4", start_x + (box_w + gap_x) * 0, start_y + (box_h + gap_y) * 1, box_w, box_h, 0, 4095);
        create_sensor_chart_box(s_log_screen, SENSOR_CH_F5, "F5", start_x + (box_w + gap_x) * 1, start_y + (box_h + gap_y) * 1, box_w, box_h, 0, 4095);
        create_sensor_chart_box(s_log_screen, SENSOR_CH_AX, "AX", start_x + (box_w + gap_x) * 2, start_y + (box_h + gap_y) * 1, box_w, box_h, -800, 800);

        create_sensor_chart_box(s_log_screen, SENSOR_CH_AY, "AY", start_x + (box_w + gap_x) * 0, start_y + (box_h + gap_y) * 2, box_w, box_h, -800, 800);
        create_sensor_chart_box(s_log_screen, SENSOR_CH_AZ, "AZ", start_x + (box_w + gap_x) * 1, start_y + (box_h + gap_y) * 2, box_w, box_h, -800, 800);
        create_sensor_chart_box(s_log_screen, SENSOR_CH_GX, "GX", start_x + (box_w + gap_x) * 2, start_y + (box_h + gap_y) * 2, box_w, box_h, -10000, 10000);

        create_sensor_chart_box(s_log_screen, SENSOR_CH_GY, "GY", start_x + (box_w + gap_x) * 0, start_y + (box_h + gap_y) * 3, box_w, box_h, -10000, 10000);
        create_sensor_chart_box(s_log_screen, SENSOR_CH_GZ, "GZ", start_x + (box_w + gap_x) * 1, start_y + (box_h + gap_y) * 3, box_w, box_h, -10000, 10000);

        s_home_time_label = lv_label_create(s_home_screen);
        style_status_label(s_home_time_label);
        lv_label_set_text(s_home_time_label, "--:--:--");
        lv_obj_align(s_home_time_label, LV_ALIGN_TOP_MID, 0, 8);

        s_home_battery_label = lv_label_create(s_home_screen);
        style_status_label(s_home_battery_label);
        lv_label_set_text(s_home_battery_label, "BAT: --");
        lv_obj_align(s_home_battery_label, LV_ALIGN_TOP_RIGHT, -10, 8);

        s_log_time_label = lv_label_create(s_log_screen);
        style_status_label(s_log_time_label);
        lv_label_set_text(s_log_time_label, "--:--:--");
        lv_obj_align(s_log_time_label, LV_ALIGN_TOP_MID, 0, 8);

        s_log_battery_label = lv_label_create(s_log_screen);
        style_status_label(s_log_battery_label);
        lv_label_set_text(s_log_battery_label, "BAT: --");
        lv_obj_align(s_log_battery_label, LV_ALIGN_TOP_RIGHT, -10, 8);

        lv_scr_load(s_home_screen);

        example_lvgl_unlock();
    }

    return true;
}
