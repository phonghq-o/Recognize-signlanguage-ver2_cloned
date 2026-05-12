#include "ai_app.h"

#include "lvgl.h"
#include "drivers_es8311.h"

static lv_obj_t *s_home_screen = NULL;
static lv_obj_t *s_ai_screen = NULL;
static lv_obj_t *s_ai_icon = NULL;
static lv_obj_t *s_ai_log_label = NULL;
static lv_obj_t *s_volume_slider = NULL;
static lv_obj_t *s_volume_value_label = NULL;
static bool s_open_transitioning = false;
static lv_timer_t *s_ai_open_timer = NULL;
static lv_obj_t *s_close_overlay = NULL;
static bool s_close_anim_running = false;
static lv_timer_t *s_close_anim_timeout_timer = NULL;
static int16_t s_icon_x = 188;
static int16_t s_icon_y = 150;
static int16_t s_icon_w = 168;
static int16_t s_icon_h = 72;
static int16_t s_screen_w = 0;
static int16_t s_screen_h = 0;

static void ai_open_timer_cb(lv_timer_t *t);
static void ai_icon_anim_set_zoom(void *obj, int32_t value);
static void close_anim_set_x(void *obj, int32_t value);
static void close_anim_set_y(void *obj, int32_t value);
static void close_anim_set_w(void *obj, int32_t value);
static void close_anim_set_h(void *obj, int32_t value);
static void close_anim_cleanup(lv_anim_t *a);
static void close_anim_timeout_cb(lv_timer_t *t);
static void start_close_to_home_animation(void);
static void volume_slider_event_cb(lv_event_t *e);
static int volume_slider_to_codec(int slider_value);
static int volume_codec_to_slider(int codec_value);

static void ai_open_event_cb(lv_event_t *e)
{
    (void)e;
    if (s_ai_screen == NULL || s_ai_icon == NULL || s_open_transitioning || s_close_anim_running) {
        return;
    }

    s_open_transitioning = true;

    lv_anim_t anim_zoom;
    lv_anim_init(&anim_zoom);
    lv_anim_set_var(&anim_zoom, s_ai_icon);
    lv_anim_set_values(&anim_zoom, 256, 360);
    lv_anim_set_time(&anim_zoom, 50);
    lv_anim_set_exec_cb(&anim_zoom, ai_icon_anim_set_zoom);
    lv_anim_start(&anim_zoom);

    if (s_ai_open_timer != NULL) {
        lv_timer_del(s_ai_open_timer);
        s_ai_open_timer = NULL;
    }

    s_ai_open_timer = lv_timer_create_basic();
    lv_timer_set_repeat_count(s_ai_open_timer, 1);
    lv_timer_set_period(s_ai_open_timer, 50);
    lv_timer_set_cb(s_ai_open_timer, ai_open_timer_cb);
}

static void ai_open_timer_cb(lv_timer_t *t)
{
    if (t == s_ai_open_timer) {
        s_ai_open_timer = NULL;
    }

    if (s_ai_icon != NULL) {
        lv_obj_set_style_transform_zoom(s_ai_icon, 256, LV_PART_MAIN);
    }

    if (s_close_anim_running) {
        s_open_transitioning = false;
        return;
    }

    if (s_ai_screen != NULL) {
        lv_scr_load(s_ai_screen);
    }

    s_open_transitioning = false;
}

static void ai_icon_anim_set_zoom(void *obj, int32_t value)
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
        if (s_ai_open_timer != NULL) {
            lv_timer_del(s_ai_open_timer);
            s_ai_open_timer = NULL;
        }
        if (s_ai_icon != NULL) {
            lv_anim_del(s_ai_icon, ai_icon_anim_set_zoom);
            lv_obj_set_style_transform_zoom(s_ai_icon, 256, LV_PART_MAIN);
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
    if (s_ai_icon != NULL) {
        lv_obj_update_layout(s_home_screen);
        lv_area_t icon_area = {};
        lv_obj_get_coords(s_ai_icon, &icon_area);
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

static void volume_slider_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t *slider = lv_event_get_target(e);
    int slider_value = lv_slider_get_value(slider);
    int codec_value = volume_slider_to_codec(slider_value);

    if (code == LV_EVENT_VALUE_CHANGED) {
        audio_codec_driver_set_volume(codec_value);

        if (s_volume_value_label != NULL) {
            lv_label_set_text_fmt(s_volume_value_label, "%d", slider_value);
        }
    } else if (code == LV_EVENT_RELEASED) {
        audio_codec_driver_save_volume_to_nvs(codec_value);
    }
}

static int volume_slider_to_codec(int slider_value)
{
    if (slider_value < 0) {
        slider_value = 0;
    } else if (slider_value > 100) {
        slider_value = 100;
    }

    return 40 + (slider_value * 45) / 100;
}

static int volume_codec_to_slider(int codec_value)
{
    if (codec_value < 40) {
        codec_value = 40;
    } else if (codec_value > 85) {
        codec_value = 85;
    }

    return (codec_value - 40) * 100 / 45;
}

bool ai_app_create(lv_obj_t *home_screen, lv_obj_t *ai_screen, const AiAppConfig *cfg)
{
    if (home_screen == NULL || ai_screen == NULL || cfg == NULL) {
        return false;
    }

    s_home_screen = home_screen;
    s_ai_screen = ai_screen;
    s_screen_w = cfg->screen_w;
    s_screen_h = cfg->screen_h;

    s_ai_icon = lv_obj_create(s_home_screen);
    lv_obj_set_size(s_ai_icon, 168, 72);
    lv_obj_align(s_ai_icon, LV_ALIGN_TOP_RIGHT, -12, 150);
    lv_obj_set_style_bg_color(s_ai_icon, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_ai_icon, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(s_ai_icon, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(s_ai_icon, 2, LV_PART_MAIN);
    lv_obj_set_style_radius(s_ai_icon, 8, LV_PART_MAIN);
    lv_obj_add_flag(s_ai_icon, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_ai_icon, ai_open_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_transform_zoom(s_ai_icon, 256, LV_PART_MAIN);
    lv_obj_set_style_transform_pivot_x(s_ai_icon, 168, LV_PART_MAIN);
    lv_obj_set_style_transform_pivot_y(s_ai_icon, 0, LV_PART_MAIN);

    lv_obj_update_layout(s_home_screen);
    lv_area_t icon_area = {};
    lv_obj_get_coords(s_ai_icon, &icon_area);
    s_icon_x = icon_area.x1;
    s_icon_y = icon_area.y1;
    s_icon_w = (int16_t)(icon_area.x2 - icon_area.x1 + 1);
    s_icon_h = (int16_t)(icon_area.y2 - icon_area.y1 + 1);

    lv_obj_t *icon_title = lv_label_create(s_ai_icon);
    lv_label_set_text(icon_title, "AI APP\nInference");
    lv_obj_set_style_text_color(icon_title, lv_color_white(), LV_PART_MAIN);
    lv_obj_center(icon_title);

    lv_obj_t *title = lv_label_create(s_ai_screen);
    lv_label_set_text(title, "AI APP");
    lv_obj_set_style_text_color(title, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(title, &lv_font_montserrat_16, LV_PART_MAIN);
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, 12, 12);

    lv_obj_t *volume_row = lv_obj_create(s_ai_screen);
    lv_obj_set_pos(volume_row, 12, 34);
    lv_obj_set_size(volume_row, cfg->screen_w - 24, 28);
    lv_obj_set_style_bg_opa(volume_row, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(volume_row, 0, LV_PART_MAIN);
    lv_obj_clear_flag(volume_row, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *volume_label = lv_label_create(volume_row);
    lv_label_set_text(volume_label, "Volume");
    lv_obj_set_style_text_color(volume_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(volume_label, LV_ALIGN_LEFT_MID, 0, 0);

    s_volume_value_label = lv_label_create(volume_row);
    lv_obj_set_style_text_color(s_volume_value_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(s_volume_value_label, LV_ALIGN_RIGHT_MID, 0, 0);

    s_volume_slider = lv_slider_create(volume_row);
    lv_slider_set_range(s_volume_slider, 0, 100);
    int volume_value = audio_codec_driver_get_volume();
    if (volume_value < 40 || volume_value > 85) {
        volume_value = 85;
    }
    int slider_value = volume_codec_to_slider(volume_value);
    lv_slider_set_value(s_volume_slider, slider_value, LV_ANIM_OFF);
    lv_obj_set_size(s_volume_slider, cfg->screen_w - 24 - 140, 8);
    lv_obj_align(s_volume_slider, LV_ALIGN_LEFT_MID, 70, 0);
    lv_obj_add_event_cb(s_volume_slider, volume_slider_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_volume_slider, volume_slider_event_cb, LV_EVENT_RELEASED, NULL);
    lv_label_set_text_fmt(s_volume_value_label, "%d", slider_value);

    lv_obj_t *log_box = lv_obj_create(s_ai_screen);
    const int16_t log_box_y = 350;
    lv_obj_set_pos(log_box, 12, log_box_y);
    lv_obj_set_size(log_box, cfg->screen_w - 24, cfg->screen_h - (log_box_y + 12));
    lv_obj_set_style_bg_color(log_box, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(log_box, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_color(log_box, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_border_width(log_box, 1, LV_PART_MAIN);
    lv_obj_set_style_radius(log_box, 6, LV_PART_MAIN);
    lv_obj_clear_flag(log_box, LV_OBJ_FLAG_SCROLLABLE);

    s_ai_log_label = lv_label_create(log_box);
    lv_label_set_text(s_ai_log_label, "sample=-- predicted=-- actual=-- infer=--us");
    lv_obj_set_style_text_color(s_ai_log_label, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_text_font(s_ai_log_label, &lv_font_montserrat_12, LV_PART_MAIN);
    lv_obj_set_width(s_ai_log_label, cfg->screen_w - 40);
    lv_label_set_long_mode(s_ai_log_label, LV_LABEL_LONG_WRAP);
    lv_obj_align(s_ai_log_label, LV_ALIGN_TOP_LEFT, 8, 8);

    return true;
}

lv_obj_t *ai_app_get_screen(void)
{
    return s_ai_screen;
}

void ai_app_request_close(void)
{
    start_close_to_home_animation();
}

void ai_app_set_inference_log(int sample_id,
                              int predicted_label,
                              int actual_label,
                              int64_t infer_us)
{
    if (s_ai_log_label == NULL) {
        return;
    }

    lv_label_set_text_fmt(s_ai_log_label,
                          "sample=%d predicted=%d actual=%d infer=%lldus",
                          sample_id,
                          predicted_label,
                          actual_label,
                          (long long)infer_us);
}
