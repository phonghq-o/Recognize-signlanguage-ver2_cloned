#include "services_lcd.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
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
#include "hal.h"
#include "setting_app.h"
#if CONFIG_AURA_PROFILE_GESTURE_BLE
#include "log_app.h"
#include "ble_app.h"
#include "air_mouse_app.h"
#include "resource_app.h"
#elif CONFIG_AURA_PROFILE_ASSISTIVE_CORE
#include "ai_app.h"
#include "sign_animation_player.h"
#endif

static const char *TAG = "example";
static SemaphoreHandle_t lvgl_mux = NULL;
static lv_obj_t *s_home_battery_label = NULL;
static lv_obj_t *s_home_time_label = NULL;
static lv_obj_t *s_home_screen = NULL;
static lv_obj_t *s_setting_screen = NULL;
#if CONFIG_AURA_PROFILE_GESTURE_BLE
static lv_obj_t *s_log_battery_label = NULL;
static lv_obj_t *s_log_time_label = NULL;
static lv_obj_t *s_log_screen = NULL;
static lv_obj_t *s_ble_screen = NULL;
static lv_obj_t *s_air_mouse_screen = NULL;
static lv_obj_t *s_resource_screen = NULL;
#elif CONFIG_AURA_PROFILE_ASSISTIVE_CORE
static lv_obj_t *s_ai_screen = NULL;
#endif
static lv_obj_t *s_notice_label = NULL;
#if CONFIG_AURA_PROFILE_ASSISTIVE_CORE
static QueueHandle_t s_chat_ui_queue = NULL;
#endif
static bool s_touch_active = false;
static int16_t s_touch_start_x = 0;
static int16_t s_touch_start_y = 0;
static int16_t s_touch_last_x = 0;
static int16_t s_touch_last_y = 0;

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

// Wi-Fi needs internal RAM for dynamic packet buffers, not just driver init.
#if CONFIG_AURA_PROFILE_ASSISTIVE_CORE
#define EXAMPLE_LVGL_BUF_HEIGHT 16
#else
#define EXAMPLE_LVGL_BUF_HEIGHT (EXAMPLE_LCD_V_RES / 8)
#endif
#define EXAMPLE_LVGL_TICK_PERIOD_MS 2
#define EXAMPLE_LVGL_TASK_MAX_DELAY_MS 500
#define EXAMPLE_LVGL_TASK_MIN_DELAY_MS 1
#define EXAMPLE_LVGL_TASK_STACK_SIZE (10 * 1024)
#define EXAMPLE_LVGL_TASK_PRIORITY 2

#if (portNUM_PROCESSORS > 1)
#define EXAMPLE_LVGL_TASK_CORE 1
#else
#define EXAMPLE_LVGL_TASK_CORE 0
#endif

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

static void example_lvgl_wait_cb(lv_disp_drv_t *drv)
{
    (void)drv;
    /* LVGL 8 busy-waits when no wait callback is installed. Yield while the
     * SH8601 DMA transaction is pending so inference/audio can run. */
    vTaskDelay(1);
}

#if CONFIG_AURA_PROFILE_ASSISTIVE_CORE
static void animation_refresh_complete(lv_disp_drv_t *drv, uint32_t time, uint32_t pixels)
{
    (void)drv;
    (void)time;
    (void)pixels;
    sign_animation_player_refresh_complete();
}
#endif

static void example_lvgl_update_cb(lv_disp_drv_t *drv)
{
    esp_lcd_panel_handle_t panel_handle = (esp_lcd_panel_handle_t)drv->user_data;

    // Flip both X and Y to rotate 180 degrees (upside down)
    esp_lcd_panel_swap_xy(panel_handle, false);
    esp_lcd_panel_mirror(panel_handle, true, true);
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
            int16_t swipe_start_min_y = (int16_t)(EXAMPLE_LCD_V_RES - 80);
            if (s_touch_start_y >= swipe_start_min_y && dy < -60 && abs(dx) < 120) {
#if CONFIG_AURA_PROFILE_GESTURE_BLE
                if (lv_scr_act() == log_app_get_screen()) {
                    log_app_request_close();
                } else
#endif
                if (lv_scr_act() == setting_app_get_screen()) {
                    setting_app_block_save(300);
                    setting_app_request_close();
#if CONFIG_AURA_PROFILE_GESTURE_BLE
                } else if (lv_scr_act() == ble_app_get_screen()) {
                    ble_app_request_close();
                } else if (lv_scr_act() == air_mouse_app_get_screen()) {
                    air_mouse_app_request_close();
                } else if (lv_scr_act() == resource_app_get_screen()) {
                    resource_app_request_close();
#elif CONFIG_AURA_PROFILE_ASSISTIVE_CORE
                } else if (lv_scr_act() == ai_app_get_screen()) {
                    ai_app_request_close();
#endif
                }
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
#if CONFIG_AURA_PROFILE_ASSISTIVE_CORE
            if (s_chat_ui_queue != NULL) {
                ChatUiEvent event = {};
                while (xQueueReceive(s_chat_ui_queue, &event, 0) == pdTRUE) {
                    ai_app_handle_chat_event(&event);
                }
            }
#endif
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

bool lcd_service_post_chat_event(const ChatUiEvent *event)
{
#if CONFIG_AURA_PROFILE_ASSISTIVE_CORE
    if (event == NULL || s_chat_ui_queue == NULL) {
        return false;
    }

    if (xQueueSend(s_chat_ui_queue, event, 0) == pdTRUE) {
        return true;
    }

    ChatUiEvent discarded = {};
    xQueueReceive(s_chat_ui_queue, &discarded, 0);
    return xQueueSend(s_chat_ui_queue, event, 0) == pdTRUE;
#else
    (void)event;
    return false;
#endif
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
#if CONFIG_AURA_PROFILE_GESTURE_BLE
        if (s_log_battery_label != NULL) {
            lv_label_set_text(s_log_battery_label, "BAT: --");
        }
#endif
    } else {
        if (s_home_battery_label != NULL) {
            lv_label_set_text_fmt(s_home_battery_label, "BAT: %d%%", percent);
        }
#if CONFIG_AURA_PROFILE_GESTURE_BLE
        if (s_log_battery_label != NULL) {
            lv_label_set_text_fmt(s_log_battery_label, "BAT: %d%%", percent);
        }
#endif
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

#if CONFIG_AURA_PROFILE_GESTURE_BLE
    if (s_log_time_label != NULL) {
        lv_label_set_text_fmt(s_log_time_label,
                              "%02u:%02u:%02u",
                              (unsigned)hour,
                              (unsigned)minute,
                              (unsigned)second);
    }
#endif

    example_lvgl_unlock();
}

void lcd_service_set_flex_values(const uint16_t *raw_values, const float *normalized_values, size_t count)
{
#if CONFIG_AURA_PROFILE_GESTURE_BLE
    if (lvgl_mux == NULL || raw_values == NULL || normalized_values == NULL || count < 5) {
        return;
    }

    if (!example_lvgl_lock(50)) {
        return;
    }

    log_app_set_flex_values(raw_values, normalized_values, count);

    example_lvgl_unlock();
#else
    (void)raw_values;
    (void)normalized_values;
    (void)count;
#endif
}

void lcd_service_set_flex_uart_stats(uint32_t req_sent, uint32_t rx_frames)
{
#if CONFIG_AURA_PROFILE_GESTURE_BLE
    if (lvgl_mux == NULL) {
        return;
    }

    if (!example_lvgl_lock(50)) {
        return;
    }

    log_app_set_flex_uart_stats(req_sent, rx_frames);

    example_lvgl_unlock();
#else
    (void)req_sent;
    (void)rx_frames;
#endif
}

void lcd_service_set_imu_values(float ax,
                                float ay,
                                float az,
                                float gx,
                                float gy,
                                float gz,
                                float temperature_c,
                                bool data_ready)
{
#if CONFIG_AURA_PROFILE_GESTURE_BLE
    if (lvgl_mux == NULL) {
        return;
    }

    if (!example_lvgl_lock(50)) {
        return;
    }

    log_app_set_imu_values(ax, ay, az, gx, gy, gz, temperature_c, data_ready);

    example_lvgl_unlock();
#else
    (void)ax;
    (void)ay;
    (void)az;
    (void)gx;
    (void)gy;
    (void)gz;
    (void)temperature_c;
    (void)data_ready;
#endif
}

void lcd_service_set_ai_inference(int sample_id,
                                  int predicted_label,
                                  int actual_label,
                                  int64_t infer_us)
{
#if CONFIG_AURA_PROFILE_ASSISTIVE_CORE
    if (lvgl_mux == NULL) {
        return;
    }

    if (!example_lvgl_lock(50)) {
        return;
    }

    ai_app_set_inference_log(sample_id, predicted_label, actual_label, infer_us);

    example_lvgl_unlock();
#else
    (void)sample_id;
    (void)predicted_label;
    (void)actual_label;
    (void)infer_us;
#endif
}

void lcd_service_show_message(const char *message)
{
    if (lvgl_mux == NULL) {
        return;
    }

    if (!example_lvgl_lock(50)) {
        return;
    }

    if (s_notice_label != NULL) {
        if (message == NULL || message[0] == '\0') {
            lv_obj_add_flag(s_notice_label, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_label_set_text(s_notice_label, message);
            lv_obj_clear_flag(s_notice_label, LV_OBJ_FLAG_HIDDEN);
            lv_obj_move_foreground(s_notice_label);
        }
    }

    example_lvgl_unlock();
}

bool lcd_service_start(const LcdServiceConfig *cfg)
{
    (void)cfg;

#if CONFIG_AURA_PROFILE_ASSISTIVE_CORE
    if (s_chat_ui_queue == NULL) {
        s_chat_ui_queue = xQueueCreate(24, sizeof(ChatUiEvent));
        if (s_chat_ui_queue == NULL) {
            ESP_LOGE(TAG, "Create chat UI queue failed");
            return false;
        }
    }
#endif

    esp_log_level_set("lcd_panel.io.i2c", ESP_LOG_NONE);
    esp_log_level_set("FT5x06", ESP_LOG_NONE);
    static lv_disp_draw_buf_t disp_buf;
    static lv_disp_drv_t disp_drv;

    ESP_LOGI(TAG, "Initialize I2C bus");
    if (!hal_i2c_is_initialized(TOUCH_HOST)) {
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
        if (i2c_err != ESP_OK) {
            ESP_LOGE(TAG, "I2C driver install failed: %s", esp_err_to_name(i2c_err));
            return false;
        }
    } else {
        ESP_LOGI(TAG, "I2C already initialized, skip install");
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
    esp_lcd_panel_io_i2c_config_t tp_io_config = ESP_LCD_TOUCH_IO_I2C_FT5x06_CONFIG();
    tp_io_config.scl_speed_hz = 0; // Required to be 0 for legacy I2C driver in ESP-IDF v5.2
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
    size_t draw_buf_pixels = EXAMPLE_LCD_H_RES * EXAMPLE_LVGL_BUF_HEIGHT;
    size_t draw_buf_bytes = draw_buf_pixels * sizeof(lv_color_t);
    lv_color_t *buf1 = heap_caps_malloc(draw_buf_bytes, MALLOC_CAP_DMA);
    if (buf1 == NULL) {
        ESP_LOGE(TAG, "LVGL buf1 allocation failed (%u bytes)", (unsigned int)draw_buf_bytes);
        return false;
    }

    /* A second internal DMA buffer lets LVGL render the next dirty region
     * while the previous region is still being transferred by QSPI DMA. */
    lv_color_t *buf2 = heap_caps_malloc(draw_buf_bytes, MALLOC_CAP_DMA);
    if (buf2 == NULL) {
        ESP_LOGW(TAG, "LVGL buf2 allocation failed (%u bytes), fallback to single buffer mode", (unsigned int)draw_buf_bytes);
    }

    lv_disp_draw_buf_init(&disp_buf, buf1, buf2, draw_buf_pixels);

    ESP_LOGI(TAG, "Register display driver to LVGL");
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = EXAMPLE_LCD_H_RES;
    disp_drv.ver_res = EXAMPLE_LCD_V_RES;
    disp_drv.flush_cb = example_lvgl_flush_cb;
    disp_drv.wait_cb = example_lvgl_wait_cb;
#if CONFIG_AURA_PROFILE_ASSISTIVE_CORE
    disp_drv.monitor_cb = animation_refresh_complete;
#endif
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
    xTaskCreatePinnedToCore(example_lvgl_port_task,
                            "LVGL",
                            EXAMPLE_LVGL_TASK_STACK_SIZE,
                            NULL,
                            EXAMPLE_LVGL_TASK_PRIORITY,
                            NULL,
                            EXAMPLE_LVGL_TASK_CORE);

    ESP_LOGI(TAG, "Create main screen UI");
    if (example_lvgl_lock(-1))
    {
        s_home_screen = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(s_home_screen, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_home_screen, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_clear_flag(s_home_screen, LV_OBJ_FLAG_SCROLLABLE);

#if CONFIG_AURA_PROFILE_GESTURE_BLE
        s_log_screen = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(s_log_screen, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_log_screen, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_clear_flag(s_log_screen, LV_OBJ_FLAG_SCROLLABLE);
#endif

        s_setting_screen = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(s_setting_screen, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_setting_screen, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_clear_flag(s_setting_screen, LV_OBJ_FLAG_SCROLLABLE);

#if CONFIG_AURA_PROFILE_GESTURE_BLE
        s_ble_screen = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(s_ble_screen, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_ble_screen, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_clear_flag(s_ble_screen, LV_OBJ_FLAG_SCROLLABLE);

        s_air_mouse_screen = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(s_air_mouse_screen, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_air_mouse_screen, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_clear_flag(s_air_mouse_screen, LV_OBJ_FLAG_SCROLLABLE);

        s_resource_screen = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(s_resource_screen, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_resource_screen, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_clear_flag(s_resource_screen, LV_OBJ_FLAG_SCROLLABLE);
#elif CONFIG_AURA_PROFILE_ASSISTIVE_CORE
        s_ai_screen = lv_obj_create(NULL);
        lv_obj_set_style_bg_color(s_ai_screen, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(s_ai_screen, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_clear_flag(s_ai_screen, LV_OBJ_FLAG_SCROLLABLE);
#endif

        lv_obj_t *title = lv_label_create(s_home_screen);
        lv_label_set_text(title, "MAIN");
        lv_obj_set_style_text_color(title, lv_color_white(), LV_PART_MAIN);
        lv_obj_set_style_text_font(title, &lv_font_montserrat_16, LV_PART_MAIN);
        lv_obj_align(title, LV_ALIGN_TOP_LEFT, 12, 12);

        lv_obj_t *apps_title = lv_label_create(s_home_screen);
        lv_label_set_text(apps_title, "Apps");
        lv_obj_set_style_text_color(apps_title, lv_color_white(), LV_PART_MAIN);
        lv_obj_align(apps_title, LV_ALIGN_TOP_LEFT, 12, 44);

#if CONFIG_AURA_PROFILE_GESTURE_BLE
        LogAppConfig log_cfg = {
            .screen_w = EXAMPLE_LCD_H_RES,
            .screen_h = EXAMPLE_LCD_V_RES,
        };
        log_app_create(s_home_screen, s_log_screen, &log_cfg);
#endif

        SettingAppConfig setting_cfg = {
            .screen_w = EXAMPLE_LCD_H_RES,
            .screen_h = EXAMPLE_LCD_V_RES,
        };
        setting_app_create(s_home_screen, s_setting_screen, &setting_cfg);

#if CONFIG_AURA_PROFILE_GESTURE_BLE
        BleAppConfig ble_cfg = {
            .screen_w = EXAMPLE_LCD_H_RES,
            .screen_h = EXAMPLE_LCD_V_RES,
        };
        ble_app_create(s_home_screen, s_ble_screen, &ble_cfg);

        AirMouseAppConfig air_mouse_cfg = {
            .screen_w = EXAMPLE_LCD_H_RES,
            .screen_h = EXAMPLE_LCD_V_RES,
        };
        air_mouse_app_create(s_home_screen, s_air_mouse_screen, &air_mouse_cfg);

        ResourceAppConfig resource_cfg = {
            .screen_w = EXAMPLE_LCD_H_RES,
            .screen_h = EXAMPLE_LCD_V_RES,
        };
        resource_app_create(s_home_screen, s_resource_screen, &resource_cfg);
#elif CONFIG_AURA_PROFILE_ASSISTIVE_CORE
        AiAppConfig ai_cfg = {
            .screen_w = EXAMPLE_LCD_H_RES,
            .screen_h = EXAMPLE_LCD_V_RES,
        };
        if (!ai_app_create(s_home_screen, s_ai_screen, &ai_cfg)) {
            ESP_LOGE(TAG, "Conversation UI creation failed");
        }
#endif

        s_home_time_label = lv_label_create(s_home_screen);
        style_status_label(s_home_time_label);
        lv_label_set_text(s_home_time_label, "--:--:--");
        lv_obj_align(s_home_time_label, LV_ALIGN_TOP_MID, 0, 8);

        s_home_battery_label = lv_label_create(s_home_screen);
        style_status_label(s_home_battery_label);
        lv_label_set_text(s_home_battery_label, "BAT: --");
        lv_obj_align(s_home_battery_label, LV_ALIGN_TOP_RIGHT, -10, 8);

#if CONFIG_AURA_PROFILE_GESTURE_BLE
        s_log_time_label = lv_label_create(s_log_screen);
        style_status_label(s_log_time_label);
        lv_label_set_text(s_log_time_label, "--:--:--");
        lv_obj_align(s_log_time_label, LV_ALIGN_TOP_MID, 0, 8);

        s_log_battery_label = lv_label_create(s_log_screen);
        style_status_label(s_log_battery_label);
        lv_label_set_text(s_log_battery_label, "BAT: --");
        lv_obj_align(s_log_battery_label, LV_ALIGN_TOP_RIGHT, -10, 8);
#endif

        s_notice_label = lv_label_create(lv_layer_top());
        style_status_label(s_notice_label);
        lv_obj_set_width(s_notice_label, EXAMPLE_LCD_H_RES - 24);
        lv_obj_set_style_text_align(s_notice_label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        lv_label_set_long_mode(s_notice_label, LV_LABEL_LONG_WRAP);
        lv_label_set_text(s_notice_label, "");
        lv_obj_align(s_notice_label, LV_ALIGN_TOP_MID, 0, 42);
        lv_obj_add_flag(s_notice_label, LV_OBJ_FLAG_HIDDEN);

        lv_scr_load(s_home_screen);

        example_lvgl_unlock();
    }

    return true;
}
