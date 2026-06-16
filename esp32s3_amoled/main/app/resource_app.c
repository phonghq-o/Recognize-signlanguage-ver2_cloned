#include "resource_app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "driver/temperature_sensor.h"

static const char *TAG = "RESOURCE_APP";

static lv_obj_t *s_home_screen = NULL;
static lv_obj_t *s_resource_screen = NULL;
static lv_obj_t *s_resource_app_icon = NULL;

static lv_obj_t *s_chip_label = NULL;
static lv_obj_t *s_uptime_label = NULL;
static lv_obj_t *s_cpu_label = NULL;
static lv_obj_t *s_ram_label = NULL;
static lv_obj_t *s_int_ram_label = NULL;
static lv_obj_t *s_psram_label = NULL;
static lv_obj_t *s_flash_label = NULL;
static lv_obj_t *s_tasks_label = NULL;
static lv_obj_t *s_temp_label = NULL;

static lv_timer_t *s_refresh_timer = NULL;

static bool s_open_transitioning = false;
static lv_timer_t *s_resource_open_timer = NULL;
static lv_obj_t *s_close_overlay = NULL;
static bool s_close_anim_running = false;
static lv_timer_t *s_close_anim_timeout_timer = NULL;

static int16_t s_icon_x = 188;
static int16_t s_icon_y = 66;
static int16_t s_icon_w = 168;
static int16_t s_icon_h = 72;
static int16_t s_screen_w = 0;
static int16_t s_screen_h = 0;

static temperature_sensor_handle_t s_temp_handle = NULL;
static bool s_temp_ready = false;

static void resource_open_event_cb(lv_event_t *e);
static void resource_open_timer_cb(lv_timer_t *t);
static void resource_refresh_timer_cb(lv_timer_t *t);
static void resource_icon_anim_set_zoom(void *obj, int32_t value);
static void close_anim_set_x(void *obj, int32_t value);
static void close_anim_set_y(void *obj, int32_t value);
static void close_anim_set_w(void *obj, int32_t value);
static void close_anim_set_h(void *obj, int32_t value);
static void close_anim_cleanup(lv_anim_t *a);
static void close_anim_timeout_cb(lv_timer_t *t);
static void start_close_to_home_animation(void);
static void update_resource_metrics(void);

static void resource_open_event_cb(lv_event_t *e)
{
    (void)e;
    if (s_resource_screen == NULL || s_resource_app_icon == NULL || s_open_transitioning || s_close_anim_running) {
        return;
    }

    s_open_transitioning = true;

    lv_anim_t anim_zoom;
    lv_anim_init(&anim_zoom);
    lv_anim_set_var(&anim_zoom, s_resource_app_icon);
    lv_anim_set_values(&anim_zoom, 256, 360);
    lv_anim_set_time(&anim_zoom, 50);
    lv_anim_set_exec_cb(&anim_zoom, resource_icon_anim_set_zoom);
    lv_anim_start(&anim_zoom);

    if (s_resource_open_timer != NULL) {
        lv_timer_del(s_resource_open_timer);
        s_resource_open_timer = NULL;
    }

    s_resource_open_timer = lv_timer_create_basic();
    lv_timer_set_repeat_count(s_resource_open_timer, 1);
    lv_timer_set_period(s_resource_open_timer, 50);
    lv_timer_set_cb(s_resource_open_timer, resource_open_timer_cb);
}

static void resource_open_timer_cb(lv_timer_t *t)
{
    if (t == s_resource_open_timer) {
        s_resource_open_timer = NULL;
    }

    if (s_resource_app_icon != NULL) {
        lv_obj_set_style_transform_zoom(s_resource_app_icon, 256, LV_PART_MAIN);
    }

    if (s_close_anim_running) {
        s_open_transitioning = false;
        return;
    }

    if (s_resource_screen != NULL) {
        lv_scr_load(s_resource_screen);
    }

    s_open_transitioning = false;
}

static void resource_icon_anim_set_zoom(void *obj, int32_t value)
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

    if (s_open_transitioning) {
        s_open_transitioning = false;
        if (s_resource_open_timer != NULL) {
            lv_timer_del(s_resource_open_timer);
            s_resource_open_timer = NULL;
        }
        if (s_resource_app_icon != NULL) {
            lv_anim_del(s_resource_app_icon, resource_icon_anim_set_zoom);
            lv_obj_set_style_transform_zoom(s_resource_app_icon, 256, LV_PART_MAIN);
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
    if (s_resource_app_icon != NULL) {
        lv_obj_update_layout(s_home_screen);
        lv_area_t icon_area = {};
        lv_obj_get_coords(s_resource_app_icon, &icon_area);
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

static float get_cpu_load_percent(void)
{
#if (configUSE_TRACE_FACILITY == 1) && (configGENERATE_RUN_TIME_STATS == 1)
    UBaseType_t task_count = uxTaskGetNumberOfTasks();
    if (task_count == 0) {
        return -1.0f;
    }

    TaskStatus_t *task_status = (TaskStatus_t *)lv_mem_alloc(task_count * sizeof(TaskStatus_t), MALLOC_CAP_DMA);
    if (task_status == NULL) {
        return -1.0f;
    }

    uint32_t total_runtime = 0;
    UBaseType_t actual = uxTaskGetSystemState(task_status, task_count, &total_runtime);
    uint64_t idle_runtime = 0;
    for (UBaseType_t i = 0; i < actual; ++i) {
        if (strncmp(task_status[i].pcTaskName, "IDLE", 4) == 0) {
            idle_runtime += task_status[i].ulRunTimeCounter;
        }
    }
    lv_mem_free(task_status);

    if (total_runtime == 0) {
        return -1.0f;
    }

    float idle_pct = (100.0f * (float)idle_runtime) / (float)total_runtime;
    float cpu_pct = 100.0f - idle_pct;
    if (cpu_pct < 0.0f) cpu_pct = 0.0f;
    if (cpu_pct > 100.0f) cpu_pct = 100.0f;
    return cpu_pct;
#else
    return -1.0f;
#endif
}

static float get_temperature_celsius(void)
{
    if (!s_temp_ready || s_temp_handle == NULL) {
        return -1000.0f;
    }

    float celsius = 0.0f;
    if (temperature_sensor_get_celsius(s_temp_handle, &celsius) != ESP_OK) {
        return -1000.0f;
    }
    return celsius;
}

static void update_resource_metrics(void)
{
    if (s_chip_label == NULL) {
        return;
    }

    esp_chip_info_t chip_info = {};
    esp_chip_info(&chip_info);

    int64_t uptime_ms = esp_timer_get_time() / 1000;
    uint32_t up_sec = (uint32_t)(uptime_ms / 1000);
    uint32_t h = up_sec / 3600;
    uint32_t m = (up_sec % 3600) / 60;
    uint32_t s = up_sec % 60;

    uint32_t cpu_mhz = (uint32_t)esp_rom_get_cpu_ticks_per_us();
    float cpu_load = get_cpu_load_percent();

    size_t heap_total = heap_caps_get_total_size(MALLOC_CAP_8BIT);
    size_t heap_free = heap_caps_get_free_size(MALLOC_CAP_8BIT);
    size_t heap_min = heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT);
    size_t heap_largest = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
    size_t heap_used = (heap_total > heap_free) ? (heap_total - heap_free) : 0;
    uint32_t heap_used_pct = (heap_total > 0) ? (uint32_t)((100ULL * heap_used) / heap_total) : 0;

    size_t int_total = heap_caps_get_total_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    size_t int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

    size_t psram_total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    size_t psram_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);

    uint32_t flash_size = 0;
    esp_err_t flash_ret = esp_flash_get_size(NULL, &flash_size);
    const esp_partition_t *running = esp_ota_get_running_partition();
    uint32_t app_part_size = (running != NULL) ? running->size : 0;
    uint32_t app_alloc_pct = (flash_size > 0) ? (uint32_t)((100ULL * app_part_size) / flash_size) : 0;

    float temperature = get_temperature_celsius();

    lv_label_set_text_fmt(s_chip_label,
                          "Chip: ESP32-S3 rev.%d | Cores: %d",
                          chip_info.revision,
                          chip_info.cores);

    lv_label_set_text_fmt(s_uptime_label,
                          "Uptime: %02lu:%02lu:%02lu",
                          (unsigned long)h,
                          (unsigned long)m,
                          (unsigned long)s);

    if (cpu_load >= 0.0f) {
        lv_label_set_text_fmt(s_cpu_label,
                              "CPU: %lu MHz | Load: %.1f%%",
                              (unsigned long)cpu_mhz,
                              (double)cpu_load);
    } else {
        lv_label_set_text_fmt(s_cpu_label,
                              "CPU: %lu MHz | Load: N/A",
                              (unsigned long)cpu_mhz);
    }

    lv_label_set_text_fmt(s_ram_label,
                          "Heap: used %lu/%lu KB (%lu%%)",
                          (unsigned long)(heap_used / 1024),
                          (unsigned long)(heap_total / 1024),
                          (unsigned long)heap_used_pct);

    lv_label_set_text_fmt(s_int_ram_label,
                          "Internal RAM: free %lu/%lu KB",
                          (unsigned long)(int_free / 1024),
                          (unsigned long)(int_total / 1024));

    lv_label_set_text_fmt(s_psram_label,
                          "PSRAM: free %lu/%lu KB",
                          (unsigned long)(psram_free / 1024),
                          (unsigned long)(psram_total / 1024));

    if (flash_ret == ESP_OK) {
        lv_label_set_text_fmt(s_flash_label,
                              "Flash: app part %lu/%lu KB (%lu%%)",
                              (unsigned long)(app_part_size / 1024),
                              (unsigned long)(flash_size / 1024),
                              (unsigned long)app_alloc_pct);
    } else {
        lv_label_set_text(s_flash_label, "Flash: N/A");
    }

    lv_label_set_text_fmt(s_tasks_label,
                          "Tasks: %lu | Min heap: %lu KB | Largest blk: %lu KB",
                          (unsigned long)uxTaskGetNumberOfTasks(),
                          (unsigned long)(heap_min / 1024),
                          (unsigned long)(heap_largest / 1024));

    if (temperature > -500.0f) {
        lv_label_set_text_fmt(s_temp_label, "Temperature: %.2f C", (double)temperature);
    } else {
        lv_label_set_text(s_temp_label, "Temperature: N/A");
    }
}

static void resource_refresh_timer_cb(lv_timer_t *t)
{
    (void)t;
    update_resource_metrics();
}

bool resource_app_create(lv_obj_t *home_screen, lv_obj_t *resource_screen, const ResourceAppConfig *cfg)
{
    if (home_screen == NULL || resource_screen == NULL || cfg == NULL) {
        return false;
    }

    s_home_screen = home_screen;
    s_resource_screen = resource_screen;
    s_screen_w = cfg->screen_w;
    s_screen_h = cfg->screen_h;

    temperature_sensor_config_t temp_cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if (temperature_sensor_install(&temp_cfg, &s_temp_handle) == ESP_OK) {
        if (temperature_sensor_enable(s_temp_handle) == ESP_OK) {
            s_temp_ready = true;
        }
    }

    s_resource_app_icon = lv_obj_create(s_home_screen);
    lv_obj_set_size(s_resource_app_icon, 168, 72);
    lv_obj_align(s_resource_app_icon, LV_ALIGN_TOP_RIGHT, -12, 66);
    lv_obj_set_style_bg_color(s_resource_app_icon, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_resource_app_icon, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_resource_app_icon, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_resource_app_icon, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(s_resource_app_icon, 8, LV_PART_MAIN);
    lv_obj_add_flag(s_resource_app_icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_resource_app_icon, resource_open_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_transform_zoom(s_resource_app_icon, 256, LV_PART_MAIN);
    lv_obj_set_style_transform_pivot_x(s_resource_app_icon, 168, LV_PART_MAIN);
    lv_obj_set_style_transform_pivot_y(s_resource_app_icon, 0, LV_PART_MAIN);

    lv_obj_update_layout(s_home_screen);
    lv_area_t icon_area = {};
    lv_obj_get_coords(s_resource_app_icon, &icon_area);
    s_icon_x = icon_area.x1;
    s_icon_y = icon_area.y1;
    s_icon_w = (int16_t)(icon_area.x2 - icon_area.x1 + 1);
    s_icon_h = (int16_t)(icon_area.y2 - icon_area.y1 + 1);

    lv_obj_t *icon_title = lv_label_create(s_resource_app_icon);
    lv_label_set_text(icon_title, "RESOURCE\nESP32-S3");
    lv_obj_set_style_text_color(icon_title, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(icon_title, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_center(icon_title);

    lv_obj_t *title = lv_label_create(s_resource_screen);
    lv_label_set_text(title, "RESOURCE APP");
    lv_obj_set_style_text_color(title, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 12, 12);

    lv_obj_t *info_box = lv_obj_create(s_resource_screen);
    lv_obj_set_pos(info_box, 12, 50);
    lv_obj_set_size(info_box, cfg->screen_w - 24, cfg->screen_h - 62);
    lv_obj_set_style_bg_color(info_box, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(info_box, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(info_box, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(info_box, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(info_box, 6, LV_PART_MAIN);
    lv_obj_clear_flag(info_box, LV_OBJ_FLAG_SCROLLABLE);

    const int x = 8;
    int y = 8;
    const int dy = 38;

    s_chip_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_chip_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_chip_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_pos(s_chip_label, x, y);

    y += dy;
    s_uptime_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_uptime_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_uptime_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_pos(s_uptime_label, x, y);

    y += dy;
    s_cpu_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_cpu_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_cpu_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_pos(s_cpu_label, x, y);

    y += dy;
    s_ram_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_ram_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_ram_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_pos(s_ram_label, x, y);

    y += dy;
    s_int_ram_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_int_ram_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_int_ram_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_pos(s_int_ram_label, x, y);

    y += dy;
    s_psram_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_psram_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_psram_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_pos(s_psram_label, x, y);

    y += dy;
    s_flash_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_flash_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_flash_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_pos(s_flash_label, x, y);

    y += dy;
    s_tasks_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_tasks_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_tasks_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_pos(s_tasks_label, x, y);

    y += dy;
    s_temp_label = lv_label_create(info_box);
    lv_obj_set_style_text_color(s_temp_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_temp_label, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_pos(s_temp_label, x, y);

    update_resource_metrics();

    if (s_refresh_timer == NULL) {
        s_refresh_timer = lv_timer_create(resource_refresh_timer_cb, 1000, NULL);
    }
    if (s_refresh_timer != NULL) {
        lv_timer_ready(s_refresh_timer);
    }

    ESP_LOGI(TAG, "Resource app created");
    return true;
}

lv_obj_t *resource_app_get_screen(void)
{
    return s_resource_screen;
}

void resource_app_request_close(void)
{
    start_close_to_home_animation();
}
