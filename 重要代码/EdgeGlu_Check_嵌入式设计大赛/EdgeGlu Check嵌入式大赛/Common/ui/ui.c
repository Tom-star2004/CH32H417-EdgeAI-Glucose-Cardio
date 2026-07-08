#include "ui.h"

#include <math.h>
#include <string.h>

#include "board_config.h"
#include "debug.h"
#include "ili9488.h"
#include "lv_port_disp.h"
#include "ui_ai.h"
#include "ui_home.h"
#include "ui_styles.h"

#define UI_RENDER_MIN_INTERVAL_MS  40U
#define UI_BOOT_DEMO_ENABLED       0U
#define UI_BOOT_DEMO_DELAY_MS      500U
#define UI_BOOT_DEMO_STEP_MS       700U
#define UI_PREPARE_LOCK_MIN_MS     0U
#define UI_AUTO_MEASURE_WAIT_MS    10000U
#define UI_CLICK_DEBUG_LOG         0U
#define UI_PERF_OVERLAY_ENABLED    0U
#define UI_PERF_UPDATE_MS          1000U
#define UI_DIAG_ANIM_ENABLED       0U
#define UI_DIAG_ANIM_PERIOD_MS     16U
#define UI_HR_MIN_BPM              35
#define UI_HR_MAX_BPM              220
#define UI_HR_JUMP_MAX_BPM         35
#define UI_SPO2_MIN_PERCENT        80
#define UI_SPO2_MAX_PERCENT        100
#define UI_SPO2_JUMP_MAX_PERCENT   8
#define UI_TEMP_MIN_TENTHS         0
#define UI_TEMP_MAX_TENTHS         500
#define UI_TEMP_JUMP_MAX_TENTHS    80
#define UI_HUMIDITY_MIN_PERCENT    0
#define UI_HUMIDITY_MAX_PERCENT    100
#define UI_HUMIDITY_JUMP_MAX       30

static ui_state_t g_state = UI_STATE_IDLE;
static ui_measurement_t g_measurement = {
    0,
    0,
    0,
    0,
    0,
    0,
    0,
    0U,
    0U,
    0U,
    0U,
    0U,
    0U,
    0U
};

static char g_ai_reply[180] = "等待AI报告\n测量结果\n完整报告请看APP";
static int g_ai_cloud_level = 0;
static uint8_t g_home_visible = 1U;
static uint8_t g_visible_page = 0xFFU;
static uint8_t g_render_pending = 0U;
static uint32_t g_last_render_ms = 0U;
static uint8_t g_ai_created = 0U;
static uint8_t g_boot_demo_step = 0U;
static uint8_t g_boot_demo_done = 0U;
static uint32_t g_boot_demo_start_ms = 0U;
static uint32_t g_last_home_action_ms = 0U;
static uint32_t g_prepare_start_ms = 0U;
static uint8_t g_measurement_armed = 0U;
static uint8_t g_measurement_restart_request = 0U;
static ui_glucose_revealed_cb_t g_glucose_revealed_cb = NULL;
static lv_obj_t * g_touch_test_title = NULL;
static lv_obj_t * g_touch_test_status = NULL;
static lv_obj_t * g_touch_test_xy = NULL;
static lv_obj_t * g_touch_test_dot = NULL;
#if UI_PERF_OVERLAY_ENABLED
static lv_obj_t * g_perf_label = NULL;
#if UI_DIAG_ANIM_ENABLED
static lv_obj_t * g_perf_dot = NULL;
static uint32_t g_perf_dot_last_ms = 0U;
static uint16_t g_perf_dot_phase = 0U;
#endif
static uint32_t g_perf_last_ms = 0U;
static lv_port_disp_stats_t g_perf_last_disp = {0};
static ili9488_stats_t g_perf_last_lcd = {0};
#endif

/* === 全局 shell（顶栏 + 底栏共用）===
 * home / ai 切页时 shell 不重绘，只 hide / show 内容区。
 * shell 顶栏的状态点 / 电量 / 底栏 active indicator 都由 ui_render_all 集中更新。 */
static ui_status_pill_t g_shell_status_pill;
static ui_battery_pill_t g_shell_battery_pill;
static ui_nav_bar_t g_shell_nav_bar;

static void ui_render_all(void);
static void ui_request_render(bool force);
static void ui_process_boot_demo(uint32_t now);
static void ui_log_click(const char * name);
static bool ui_event_target_belongs_to_current(lv_event_t * e);
static void ui_build_ai_report_text(const char * text, int level);
#if UI_PERF_OVERLAY_ENABLED
static void ui_perf_overlay_create(lv_obj_t * parent);
static void ui_perf_overlay_process(uint32_t now);
#endif
static int ui_abs_int(int value);
static uint8_t ui_accept_int_sample(int * stored,
                                    uint8_t * valid,
                                    int value,
                                    int min_value,
                                    int max_value,
                                    int max_jump);

static bool ui_event_target_belongs_to_current(lv_event_t * e)
{
    lv_obj_t * target = (lv_obj_t *)lv_event_get_target(e);
    lv_obj_t * current = (lv_obj_t *)lv_event_get_current_target(e);

    while(target != NULL) {
        if(target == current) {
            return true;
        }
        target = lv_obj_get_parent(target);
    }

    return false;
}

static int ui_abs_int(int value)
{
    return (value < 0) ? -value : value;
}

static uint8_t ui_accept_int_sample(int * stored,
                                    uint8_t * valid,
                                    int value,
                                    int min_value,
                                    int max_value,
                                    int max_jump)
{
    if((stored == NULL) || (valid == NULL)) {
        return 0U;
    }

    if((value < min_value) || (value > max_value)) {
        return 0U;
    }

    if((*valid != 0U) && (max_jump > 0) &&
       (ui_abs_int(value - *stored) > max_jump)) {
        return 0U;
    }

    if((*valid == 0U) || (*stored != value)) {
        *stored = value;
        *valid = 1U;
        return 1U;
    }

    return 0U;
}

static void ui_log_click(const char * name)
{
#if UI_CLICK_DEBUG_LOG
    lv_indev_t * indev;
    lv_point_t point = {0, 0};

    indev = lv_indev_active();
    if(indev != NULL) {
        lv_indev_get_point(indev, &point);
    }

    printf("[UI] click %s x=%ld y=%ld page=%s state=%d\r\n",
           name,
           (long)point.x,
           (long)point.y,
           g_home_visible ? "home" : "ai",
           (int)g_state);
#else
    (void)name;
#endif
}

static void ui_build_ai_report_text(const char * text, int level)
{
    (void)text;

    if(level >= 2) {
        (void)snprintf(g_ai_reply,
                       sizeof(g_ai_reply),
                       "告警请关注\n心率血氧复测\n结果异常请复测");
    }
    else if(level == 1) {
        (void)snprintf(g_ai_reply,
                       sizeof(g_ai_reply),
                       "建议请关注\n趋势稳定\n心率血氧复测");
    }
    else {
        (void)snprintf(g_ai_reply,
                       sizeof(g_ai_reply),
                       "状态正常\n血糖趋势稳定\n完整报告请看APP");
    }
}

#if UI_PERF_OVERLAY_ENABLED
static void ui_perf_overlay_create(lv_obj_t * parent)
{
    g_perf_label = lv_label_create(parent);
    lv_label_set_text(g_perf_label, "FPS --");
    ui_apply_text_style(g_perf_label, ui_font_small(), UI_COLOR_RED);
    lv_obj_set_style_bg_color(g_perf_label, lv_color_hex(UI_COLOR_CARD), 0);
    lv_obj_set_style_bg_opa(g_perf_label, LV_OPA_80, 0);
    lv_obj_set_style_pad_left(g_perf_label, 4, 0);
    lv_obj_set_style_pad_right(g_perf_label, 4, 0);
    lv_obj_set_style_pad_top(g_perf_label, 1, 0);
    lv_obj_set_style_pad_bottom(g_perf_label, 1, 0);
    lv_obj_set_style_border_width(g_perf_label, 1, 0);
    lv_obj_set_style_border_color(g_perf_label, lv_color_hex(UI_COLOR_RED), 0);
    lv_obj_set_style_radius(g_perf_label, 3, 0);
    lv_obj_set_pos(g_perf_label, 416, 42);
    ui_clear_scroll(g_perf_label);

#if UI_DIAG_ANIM_ENABLED
    g_perf_dot = lv_obj_create(parent);
    lv_obj_set_size(g_perf_dot, 14, 14);
    lv_obj_set_pos(g_perf_dot, 350, 44);
    lv_obj_set_style_bg_color(g_perf_dot, lv_color_hex(UI_COLOR_RED), 0);
    lv_obj_set_style_bg_opa(g_perf_dot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_perf_dot, 0, 0);
    lv_obj_set_style_radius(g_perf_dot, 2, 0);
    ui_clear_scroll(g_perf_dot);
    lv_obj_move_foreground(g_perf_dot);
    g_perf_dot_last_ms = board_millis();
#endif

    g_perf_last_ms = board_millis();
    lv_port_disp_get_stats(&g_perf_last_disp);
    ili9488_get_stats(&g_perf_last_lcd);
}

static void ui_perf_overlay_process(uint32_t now)
{
    lv_port_disp_stats_t disp_stats;
    ili9488_stats_t lcd_stats;
    uint32_t elapsed_ms;
    uint32_t frame_delta;
    uint32_t flush_delta;
    uint32_t pixel_delta;
    uint32_t flush_ms_delta;
    uint32_t dma_chunk_delta;
    uint32_t dma_byte_delta;
    uint32_t fps10;
    uint32_t flush_s;
    uint32_t kpixels_s;
    uint32_t dma_kbytes_s;
    uint32_t avg_flush_ms;
    char text[64];

    if(g_perf_label == NULL) {
        return;
    }

#if UI_DIAG_ANIM_ENABLED
    if((g_perf_dot != NULL) &&
       ((now < g_perf_dot_last_ms) || ((now - g_perf_dot_last_ms) >= UI_DIAG_ANIM_PERIOD_MS))) {
        uint16_t x;

        g_perf_dot_last_ms = now;
        g_perf_dot_phase = (uint16_t)((g_perf_dot_phase + 5U) % 58U);
        x = (g_perf_dot_phase <= 29U)
                ? (uint16_t)(350U + g_perf_dot_phase)
                : (uint16_t)(350U + (58U - g_perf_dot_phase));
        lv_obj_set_x(g_perf_dot, (lv_coord_t)x);
        lv_obj_move_foreground(g_perf_dot);
    }
#endif

    if(now < g_perf_last_ms) {
        g_perf_last_ms = now;
        return;
    }

    elapsed_ms = now - g_perf_last_ms;
    if(elapsed_ms < UI_PERF_UPDATE_MS) {
        return;
    }

    lv_port_disp_get_stats(&disp_stats);
    ili9488_get_stats(&lcd_stats);

    frame_delta = disp_stats.frame_count - g_perf_last_disp.frame_count;
    flush_delta = disp_stats.flush_count - g_perf_last_disp.flush_count;
    pixel_delta = disp_stats.pixel_count - g_perf_last_disp.pixel_count;
    flush_ms_delta = disp_stats.total_flush_ms - g_perf_last_disp.total_flush_ms;
    dma_chunk_delta = lcd_stats.dma_chunks - g_perf_last_lcd.dma_chunks;
    dma_byte_delta = lcd_stats.dma_bytes - g_perf_last_lcd.dma_bytes;

    fps10 = (frame_delta * 10000U) / elapsed_ms;
    flush_s = (flush_delta * 1000U) / elapsed_ms;
    kpixels_s = pixel_delta / elapsed_ms;
    dma_kbytes_s = dma_byte_delta / elapsed_ms;
    avg_flush_ms = (flush_delta > 0U) ? (flush_ms_delta / flush_delta) : 0U;

    (void)snprintf(text,
                   sizeof(text),
                   "FPS %lu.%lu\nFL %lu/s %lums\nDMA %lu/s %luKB",
                   (unsigned long)(fps10 / 10U),
                   (unsigned long)(fps10 % 10U),
                   (unsigned long)flush_s,
                   (unsigned long)disp_stats.max_flush_ms,
                   (unsigned long)((dma_chunk_delta * 1000U) / elapsed_ms),
                   (unsigned long)dma_kbytes_s);
    (void)ui_set_label_text_if_changed(g_perf_label, text);
    lv_obj_move_foreground(g_perf_label);

    printf("[FPS] fps=%lu.%lu frames=%lu flush=%lu/s avg=%lums max=%lums maxpx=%lu pix=%luK/s dma=%lu/s %luKB/s ready=%u\r\n",
           (unsigned long)(fps10 / 10U),
           (unsigned long)(fps10 % 10U),
           (unsigned long)frame_delta,
           (unsigned long)flush_s,
           (unsigned long)avg_flush_ms,
           (unsigned long)disp_stats.max_flush_ms,
           (unsigned long)disp_stats.max_flush_pixels,
           (unsigned long)kpixels_s,
           (unsigned long)((dma_chunk_delta * 1000U) / elapsed_ms),
           (unsigned long)dma_kbytes_s,
           (unsigned)lcd_stats.dma_ready);

    g_perf_last_ms = now;
    g_perf_last_disp = disp_stats;
    g_perf_last_lcd = lcd_stats;
}
#endif

static void resolve_status(const char ** text, lv_color_t * color)
{
    switch(g_state) {
        case UI_STATE_PREPARING:
            *text = "准备";
            *color = lv_color_hex(UI_COLOR_ORANGE);
            break;

        case UI_STATE_MEASURING:
            *text = "测量中";
            *color = lv_color_hex(UI_COLOR_PRIMARY);
            break;

        case UI_STATE_ERROR:
            *text = "告警";
            *color = lv_color_hex(UI_COLOR_RED);
            break;

        default:
            *text = "就绪";
            *color = lv_color_hex(UI_COLOR_GOOD);
            break;
    }
}

static void set_state(ui_state_t state)
{
    g_state = state;
    ui_request_render(false);
}

static void set_state_deferred(ui_state_t state)
{
    g_state = state;
    g_render_pending = 1U;
}

static void begin_measurement_flow(void)
{
    printf("[UI] start measurement: enter measuring\r\n");
    g_measurement.glucose_valid = 0U;
    g_measurement.glucose_revealed = 0U;
    g_measurement.glucose_progress = 0;
    g_measurement_restart_request = 1U;
    g_measurement_armed = 1U;
    g_home_visible = 1U;
    g_prepare_start_ms = board_millis();
    set_state(UI_STATE_MEASURING);
}

static void show_home_event_cb(lv_event_t * e)
{
    static uint32_t last_nav_ms = 0U;
    uint32_t now = board_millis();

    if(!ui_event_target_belongs_to_current(e)) {
        return;
    }
    lv_event_stop_bubbling(e);
    if((now >= last_nav_ms) && ((now - last_nav_ms) < 120U)) {
        return;
    }
    last_nav_ms = now;
    ui_log_click("nav_home");
    ui_show_home();
}

static void show_ai_event_cb(lv_event_t * e)
{
    static uint32_t last_nav_ms = 0U;
    uint32_t now = board_millis();

    if(!ui_event_target_belongs_to_current(e)) {
        return;
    }
    lv_event_stop_bubbling(e);
    if((now >= last_nav_ms) && ((now - last_nav_ms) < 120U)) {
        return;
    }
    last_nav_ms = now;
    ui_log_click("nav_ai");
    ui_show_ai();
}

static void home_action_event_cb(lv_event_t * e)
{
    uint32_t now = board_millis();

    if(!ui_event_target_belongs_to_current(e)) {
        return;
    }
    lv_event_stop_bubbling(e);

    if((now >= g_last_home_action_ms) && ((now - g_last_home_action_ms) < 180U)) {
        return;
    }
    g_last_home_action_ms = now;

    ui_log_click("home_action");
    ui_show_home();

    if(g_state == UI_STATE_IDLE || g_state == UI_STATE_ERROR) {
        begin_measurement_flow();
        return;
    }

    if(g_state == UI_STATE_PREPARING || g_state == UI_STATE_MEASURING) {
        printf("[UI] start ignored: sensor not ready yet\r\n");
        return;
    }

    if(g_measurement.glucose_valid == 0U) {
        return;
    }

    if(g_measurement.glucose_revealed != 0U) {
        printf("[UI] glucose result hidden, back to idle\r\n");
        g_measurement.glucose_valid = 0U;
        g_measurement.glucose_revealed = 0U;
        g_measurement.glucose_progress = 0;
        g_measurement.glucose_tenths = 0;
        g_measurement_armed = 0U;
        set_state(UI_STATE_IDLE);
        return;
    }

    g_measurement.glucose_revealed = 1U;
    printf("[UI] glucose reveal toggled: %s\r\n",
           g_measurement.glucose_revealed ? "show" : "hide");
    set_state_deferred(UI_STATE_RESULT_REVEALED);
    ui_request_render(true);
    if(g_glucose_revealed_cb != NULL) {
        g_glucose_revealed_cb(g_measurement.glucose_tenths, &g_measurement);
    }
}

static void ai_quick_event_cb(lv_event_t * e)
{
    const char * action = (const char *)lv_event_get_user_data(e);

    if(!ui_event_target_belongs_to_current(e)) {
        return;
    }
    lv_event_stop_bubbling(e);

    if(action == NULL) {
        return;
    }

    ui_log_click(action);

    if(strcmp(action, "guide") == 0) {
        strcpy(g_ai_reply, "请放手指，开始测量");
    }
    else if(strcmp(action, "result") == 0) {
        strcpy(g_ai_reply, "血糖结果已缓存");
    }
    else if(strcmp(action, "state") == 0) {
        strcpy(g_ai_reply, "心率血氧温湿度");
    }
    else if(strcmp(action, "trend") == 0) {
        strcpy(g_ai_reply, "再次测量可刷新");
    }

    ui_request_render(true);
}

static void ai_send_event_cb(lv_event_t * e)
{
    if(!ui_event_target_belongs_to_current(e)) {
        return;
    }
    lv_event_stop_bubbling(e);
    ui_log_click("ai_send");
    strcpy(g_ai_reply, "点击显示结果");
    ui_request_render(true);
}

static void ui_render_all(void)
{
    const char * status_text;
    lv_color_t status_color;
    bool page_switched = false;

    resolve_status(&status_text, &status_color);

    /* shell 顶栏状态 / 电量 / 底栏 indicator 由这里集中更新。
     * shell 自身的对象树切页时不动，节省整屏脏区。 */
    ui_update_status_pill(&g_shell_status_pill, status_text, status_color);
    ui_update_battery_pill(&g_shell_battery_pill,
                           g_measurement.battery_percent,
                           g_measurement.battery_valid != 0U);
    ui_update_nav_bar(&g_shell_nav_bar, g_home_visible != 0U);

    if(g_visible_page != g_home_visible) {
        if(g_home_visible != 0U) {
            if(g_ai_created != 0U) {
                ui_ai_show(false);
            }
            ui_home_show(true);
        }
        else {
            ui_home_show(false);
            if(g_ai_created != 0U) {
                ui_ai_show(true);
            }
        }
        g_visible_page = g_home_visible;
        page_switched = true;
        /* R3: 不再调用整屏 invalidate。ui_*_show() 内部 lv_obj_invalidate(g_page) +
         * hidden flag 切换会自动失效隐藏对象的覆盖区域。shell 顶栏底栏不被失效，切页只重绘内容区。 */
    }

    if(g_home_visible != 0U) {
        ui_home_render(g_state, &g_measurement, status_text, status_color);
    }
    else if(g_ai_created != 0U) {
        ui_ai_render(g_state, &g_measurement, status_text, status_color, g_ai_reply, g_ai_cloud_level);
    }

    if(page_switched) {
        /* 切页后立即触发一次重绘：先完成 ui_*_render 填值再 flush，
         * 否则第一次切到 ai 时 ui_ai_create 刚惰性建好、widget 默认空，
         * 此处若提前 refr 会把"空白页"推到屏上。
         * 仅切页时触发，普通数值更新仍走 LVGL 自己的 timer，避免阻塞主循环。 */
        lv_refr_now(NULL);
    }

    g_last_render_ms = board_millis();
    g_render_pending = 0U;
}

static void ui_request_render(bool force)
{
    uint32_t now = board_millis();

    if(force || (now < g_last_render_ms) || ((now - g_last_render_ms) >= UI_RENDER_MIN_INTERVAL_MS)) {
        ui_render_all();
    }
    else {
        g_render_pending = 1U;
    }
}

static void ui_process_boot_demo(uint32_t now)
{
#if UI_BOOT_DEMO_ENABLED
    uint32_t elapsed_ms;

    if((g_boot_demo_done != 0U) || (g_home_visible == 0U)) {
        return;
    }

    if(now < g_boot_demo_start_ms) {
        g_boot_demo_start_ms = now;
        return;
    }

    elapsed_ms = now - g_boot_demo_start_ms;

    /* 开机只演示 3 次刷新节奏，第三次仍然只把血糖写入缓存，不直接显示。 */
    if((g_boot_demo_step == 0U) && (elapsed_ms >= UI_BOOT_DEMO_DELAY_MS)) {
        ui_update_sensor_data(72, 97, 26.5f, 55);
        ui_update_battery(86);
        ui_update_glucose_progress(34);
        ui_home_set_measuring();
        g_boot_demo_step = 1U;
        return;
    }

    if((g_boot_demo_step == 1U) &&
       (elapsed_ms >= (UI_BOOT_DEMO_DELAY_MS + UI_BOOT_DEMO_STEP_MS))) {
        ui_update_sensor_data(76, 98, 26.8f, 57);
        ui_update_battery(84);
        ui_update_glucose_progress(67);
        g_boot_demo_step = 2U;
        return;
    }

    if((g_boot_demo_step == 2U) &&
       (elapsed_ms >= (UI_BOOT_DEMO_DELAY_MS + (UI_BOOT_DEMO_STEP_MS * 2U)))) {
        ui_update_sensor_data(74, 99, 26.6f, 54);
        ui_update_battery(82);
        ui_update_glucose_progress(96);
        ui_update_glucose(58);
        g_boot_demo_step = 3U;
        g_boot_demo_done = 1U;
    }
#else
    (void)now;
#endif
}

static void ui_process_measurement_timeout(uint32_t now)
{
    if((g_measurement_armed == 0U) || (g_state != UI_STATE_PREPARING)) {
        return;
    }

    if(now < g_prepare_start_ms) {
        g_prepare_start_ms = now;
        return;
    }

    if((now - g_prepare_start_ms) >= UI_AUTO_MEASURE_WAIT_MS) {
        printf("[UI] measurement wait timeout: preparing -> measuring\r\n");
        ui_measurement_ready();
    }
}

void ui_init(void)
{
    lv_obj_t * screen = lv_screen_active();
    lv_obj_t * top_panel;
    lv_obj_t * top_line;
    lv_obj_t * content_host;

    printf("[INIT] ui: styles begin\r\n");
    ui_styles_init();
    printf("[INIT] ui: screen style begin\r\n");
    ui_style_screen(screen);

    /* shell 背景：屏幕级渐变 + 一个 hero 装饰圆 */
    ui_create_screen_decor(screen);

    /* shell 顶栏 480x40，透明背景让底层渐变穿透 */
    top_panel = lv_obj_create(screen);
    lv_obj_set_size(top_panel, 480, 40);
    lv_obj_set_pos(top_panel, 0, 0);
    lv_obj_set_style_bg_opa(top_panel, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(top_panel, 0, 0);
    lv_obj_set_style_pad_all(top_panel, 0, 0);
    lv_obj_set_style_shadow_width(top_panel, 0, 0);
    ui_clear_scroll(top_panel);
    ui_create_header(top_panel, NULL);
    ui_create_status_pill(top_panel, &g_shell_status_pill, 296, 8, 80);
    ui_create_battery_pill(top_panel, &g_shell_battery_pill, 384, 8, 84);

    /* shell 顶栏下方 1px hairline 分隔 */
    top_line = lv_obj_create(screen);
    lv_obj_set_size(top_line, 480, 1);
    lv_obj_set_pos(top_line, 0, 40);
    ui_style_hairline(top_line, false);

    /* shell 中间内容容器，home / ai 都在这里面创建 480x226 子页面，切页只动这一区 */
    content_host = lv_obj_create(screen);
    lv_obj_set_size(content_host, 480, 226);
    lv_obj_set_pos(content_host, 0, 42);
    lv_obj_set_style_bg_opa(content_host, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(content_host, 0, 0);
    lv_obj_set_style_pad_all(content_host, 0, 0);
    lv_obj_set_style_shadow_width(content_host, 0, 0);
    ui_clear_scroll(content_host);

    /* shell 底栏 tab + active indicator 细线 */
    ui_create_nav_bar(screen, &g_shell_nav_bar, show_home_event_cb, show_ai_event_cb);
    ui_update_nav_bar(&g_shell_nav_bar, true);
#if UI_PERF_OVERLAY_ENABLED
    ui_perf_overlay_create(screen);
#endif

    printf("[INIT] ui: home create begin\r\n");
    ui_home_create(content_host, home_action_event_cb, show_ai_event_cb);
    printf("[INIT] ui: ai create begin\r\n");
    ui_ai_create(content_host, show_home_event_cb, ai_quick_event_cb, ai_send_event_cb);
    ui_ai_show(false);
    g_ai_created = 1U;
    printf("[INIT] ui: ai create done\r\n");
    g_home_visible = 1U;
    g_boot_demo_step = 0U;
    g_boot_demo_done = 0U;
    g_boot_demo_start_ms = board_millis();
    printf("[INIT] ui: first render begin\r\n");
    ui_request_render(true);
    printf("[INIT] ui: first render done\r\n");
}

void ui_touch_test_init(void)
{
    lv_obj_t * screen = lv_screen_active();
    lv_obj_t * page;
    lv_obj_t * stripe;
    lv_obj_t * card;
    lv_obj_t * label;

    ui_styles_init();
    ui_style_screen(screen);

    page = lv_obj_create(screen);
    lv_obj_set_size(page, BOARD_LCD_HOR_RES, BOARD_LCD_VER_RES);
    lv_obj_set_pos(page, 0, 0);
    lv_obj_set_style_bg_color(page, lv_color_hex(0xEFFAF8), 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(page, 0, 0);
    lv_obj_set_style_radius(page, 0, 0);
    lv_obj_remove_flag(page, LV_OBJ_FLAG_CLICKABLE);
    ui_clear_scroll(page);

    stripe = lv_obj_create(page);
    lv_obj_set_size(stripe, BOARD_LCD_HOR_RES, 44);
    lv_obj_set_pos(stripe, 0, 0);
    lv_obj_set_style_bg_color(stripe, lv_color_hex(0x00A99D), 0);
    lv_obj_set_style_bg_opa(stripe, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(stripe, 0, 0);
    lv_obj_set_style_radius(stripe, 0, 0);
    lv_obj_remove_flag(stripe, LV_OBJ_FLAG_CLICKABLE);
    ui_clear_scroll(stripe);

    card = lv_obj_create(page);
    lv_obj_set_size(card, 420, 210);
    lv_obj_set_pos(card, 30, 72);
    lv_obj_set_style_bg_color(card, lv_color_hex(UI_COLOR_CARD), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 2, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x00A99D), 0);
    lv_obj_set_style_radius(card, 22, 0);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_CLICKABLE);
    ui_clear_scroll(card);

    label = lv_label_create(stripe);
    lv_label_set_text(label, "TOUCH RAW TEST");
    ui_apply_text_style(label, ui_font_title(), UI_COLOR_CARD);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, 0);

    g_touch_test_title = lv_label_create(card);
    lv_label_set_text(g_touch_test_title, "Touch Test");
    ui_apply_text_style(g_touch_test_title, ui_font_number(), UI_COLOR_TEXT);
    lv_obj_align(g_touch_test_title, LV_ALIGN_TOP_MID, 0, 22);

    g_touch_test_status = lv_label_create(card);
    lv_label_set_text(g_touch_test_status, "Serial log only");
    ui_apply_text_style(g_touch_test_status, ui_font_title(), UI_COLOR_PRIMARY);
    lv_obj_align(g_touch_test_status, LV_ALIGN_CENTER, 0, -20);

    g_touch_test_xy = lv_label_create(card);
    lv_label_set_text(g_touch_test_xy, "watch UART: raw_touch pressed/released");
    ui_apply_text_style(g_touch_test_xy, ui_font_title(), UI_COLOR_MUTED);
    lv_obj_align(g_touch_test_xy, LV_ALIGN_CENTER, 0, 26);

    g_touch_test_dot = lv_obj_create(card);
    lv_obj_set_size(g_touch_test_dot, 34, 34);
    lv_obj_align(g_touch_test_dot, LV_ALIGN_BOTTOM_MID, 0, -20);
    lv_obj_set_style_radius(g_touch_test_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(g_touch_test_dot, lv_color_hex(0x00A99D), 0);
    lv_obj_set_style_bg_opa(g_touch_test_dot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_touch_test_dot, 0, 0);
    ui_clear_scroll(g_touch_test_dot);

    lv_obj_invalidate(screen);
}

void ui_touch_test_process(void)
{
    /* Intentionally empty: touch coordinates are printed by main.c raw polling.
     * This isolates the touch driver from LVGL object event/redraw side effects.
     */
}

void ui_process(void)
{
    uint32_t now;

    now = board_millis();
    ui_process_boot_demo(now);
    ui_process_measurement_timeout(now);
#if UI_PERF_OVERLAY_ENABLED
    ui_perf_overlay_process(now);
#endif

    if(g_render_pending == 0U) {
        return;
    }

    if((now < g_last_render_ms) || ((now - g_last_render_ms) >= UI_RENDER_MIN_INTERVAL_MS)) {
        ui_render_all();
    }
}

void ui_show_home(void)
{
    if(g_home_visible == 0U) {
        g_home_visible = 1U;
        ui_request_render(true);
    }
}

void ui_show_ai(void)
{
    lv_obj_t * screen;

    if(g_ai_created == 0U) {
        screen = lv_screen_active();
        printf("[UI] ai create begin\r\n");
        ui_ai_create(screen, show_home_event_cb, ai_quick_event_cb, ai_send_event_cb);
        g_ai_created = 1U;
        printf("[UI] ai create done\r\n");
    }

    if(g_home_visible != 0U) {
        g_home_visible = 0U;
        ui_request_render(true);
    }
}

void ui_home_set_idle(void)
{
    g_measurement_armed = 0U;
    g_home_visible = 1U;
    set_state(UI_STATE_IDLE);
}

void ui_home_set_measuring(void)
{
    if(g_measurement.glucose_progress <= 0) {
        g_measurement.glucose_progress = 68;
    }

    g_home_visible = 1U;
    g_measurement_armed = 1U;
    set_state(UI_STATE_MEASURING);
}

void ui_update_sensor_data(int heart_rate, int spo2, float temperature, int humidity)
{
    uint8_t changed = 0U;
    int value_tenths;

    if(ui_accept_int_sample(&g_measurement.heart_rate,
                            &g_measurement.heart_rate_valid,
                            heart_rate,
                            UI_HR_MIN_BPM,
                            UI_HR_MAX_BPM,
                            UI_HR_JUMP_MAX_BPM) != 0U) {
        changed = 1U;
    }

    if(ui_accept_int_sample(&g_measurement.blood_oxygen,
                            &g_measurement.blood_oxygen_valid,
                            spo2,
                            UI_SPO2_MIN_PERCENT,
                            UI_SPO2_MAX_PERCENT,
                            UI_SPO2_JUMP_MAX_PERCENT) != 0U) {
        changed = 1U;
    }

    value_tenths = (int)lroundf(temperature * 10.0f);
    if(ui_accept_int_sample(&g_measurement.temperature_tenths,
                            &g_measurement.temperature_valid,
                            value_tenths,
                            UI_TEMP_MIN_TENTHS,
                            UI_TEMP_MAX_TENTHS,
                            UI_TEMP_JUMP_MAX_TENTHS) != 0U) {
        changed = 1U;
    }

    if(ui_accept_int_sample(&g_measurement.humidity,
                            &g_measurement.humidity_valid,
                            humidity,
                            UI_HUMIDITY_MIN_PERCENT,
                            UI_HUMIDITY_MAX_PERCENT,
                            UI_HUMIDITY_JUMP_MAX) != 0U) {
        changed = 1U;
    }

    if(changed != 0U) {
        ui_request_render(false);
    }
}

void ui_update_glucose_progress(int progress)
{
    if(progress < 0) {
        progress = 0;
    }
    if(progress > 100) {
        progress = 100;
    }

    if(g_measurement.glucose_progress == progress) {
        return;
    }

    g_measurement.glucose_progress = progress;

    if(g_state == UI_STATE_PREPARING || g_state == UI_STATE_MEASURING) {
        ui_request_render(false);
    }
}

void ui_start_measurement(void)
{
    begin_measurement_flow();
}

void ui_update_glucose(int value_tenths)
{
    if(value_tenths <= 0) {
        return;
    }

    if((g_measurement.glucose_tenths == value_tenths) &&
       (g_measurement.glucose_valid != 0U) &&
       (g_state == UI_STATE_RESULT_PENDING)) {
        return;
    }

    g_measurement.glucose_tenths = value_tenths;
    g_measurement.glucose_valid = 1U;
    g_measurement.glucose_revealed = 0U;
    g_measurement.glucose_progress = 100;
    g_measurement_armed = 0U;
    printf("[UI] glucose result cached, touch glucose card to reveal\r\n");
    set_state(UI_STATE_RESULT_PENDING);
}

void ui_update_temperature(int value_tenths)
{
    if(ui_accept_int_sample(&g_measurement.temperature_tenths,
                            &g_measurement.temperature_valid,
                            value_tenths,
                            UI_TEMP_MIN_TENTHS,
                            UI_TEMP_MAX_TENTHS,
                            UI_TEMP_JUMP_MAX_TENTHS) != 0U) {
        ui_request_render(false);
    }
}

void ui_update_humidity(int value)
{
    if(ui_accept_int_sample(&g_measurement.humidity,
                            &g_measurement.humidity_valid,
                            value,
                            UI_HUMIDITY_MIN_PERCENT,
                            UI_HUMIDITY_MAX_PERCENT,
                            UI_HUMIDITY_JUMP_MAX) != 0U) {
        ui_request_render(false);
    }
}

void ui_update_heart_rate(int value)
{
    if(ui_accept_int_sample(&g_measurement.heart_rate,
                            &g_measurement.heart_rate_valid,
                            value,
                            UI_HR_MIN_BPM,
                            UI_HR_MAX_BPM,
                            UI_HR_JUMP_MAX_BPM) != 0U) {
        ui_request_render(false);
    }
}

void ui_update_blood_oxygen(int value)
{
    if(ui_accept_int_sample(&g_measurement.blood_oxygen,
                            &g_measurement.blood_oxygen_valid,
                            value,
                            UI_SPO2_MIN_PERCENT,
                            UI_SPO2_MAX_PERCENT,
                            UI_SPO2_JUMP_MAX_PERCENT) != 0U) {
        ui_request_render(false);
    }
}

void ui_update_battery(int value)
{
    uint8_t new_valid;

    new_valid = (uint8_t)((value >= 0 && value <= 100) ? 1U : 0U);
    if((g_measurement.battery_valid == new_valid) &&
       ((new_valid == 0U) || (g_measurement.battery_percent == value))) {
        return;
    }

    if(value >= 0 && value <= 100) {
        g_measurement.battery_percent = value;
        g_measurement.battery_valid = 1U;
    }
    else {
        g_measurement.battery_valid = 0U;
    }

    ui_request_render(false);
}

void ui_update_ai_advice(const char *text, int level)
{
    if(text == NULL || text[0] == '\0') {
        return;
    }

    ui_build_ai_report_text(text, level);
    g_ai_cloud_level = level;
    (void)g_ai_cloud_level;
    ui_request_render(true);
}

void ui_set_glucose_revealed_callback(ui_glucose_revealed_cb_t cb)
{
    g_glucose_revealed_cb = cb;
}

void ui_measurement_ready(void)
{
    if(g_state == UI_STATE_PREPARING || g_state == UI_STATE_IDLE) {
        if(g_measurement.glucose_progress <= 0) {
            g_measurement.glucose_progress = 68;
        }
        g_measurement_armed = 1U;
        set_state(UI_STATE_MEASURING);
    }
}

bool ui_is_waiting_sensor(void)
{
    return g_state == UI_STATE_PREPARING;
}

bool ui_is_measuring(void)
{
    return g_state == UI_STATE_MEASURING;
}

bool ui_prepare_lock_elapsed(void)
{
    uint32_t now;

    if(g_state != UI_STATE_PREPARING) {
        return true;
    }

    now = board_millis();
    if(now < g_prepare_start_ms) {
        g_prepare_start_ms = now;
        return false;
    }

    return (now - g_prepare_start_ms) >= UI_PREPARE_LOCK_MIN_MS;
}

bool ui_can_accept_glucose_result(void)
{
    return (g_measurement_armed != 0U) &&
           ((g_state == UI_STATE_PREPARING) || (g_state == UI_STATE_MEASURING));
}

bool ui_consume_measurement_restart_request(void)
{
    if(g_measurement_restart_request == 0U) {
        return false;
    }

    g_measurement_restart_request = 0U;
    return true;
}
