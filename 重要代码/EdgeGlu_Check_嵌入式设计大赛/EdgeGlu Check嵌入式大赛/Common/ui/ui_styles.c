#include "ui_styles.h"

#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(font_cn_14);
LV_FONT_DECLARE(font_cn_16);
LV_FONT_DECLARE(lv_font_source_han_sans_sc_14_cjk);

/* 字体选型规则见 Common/ui/FONT_RULES.md，避免因字形覆盖不一致出现方框。 */

#define UI_ENABLE_STATUS_DOT_ANIM  0U
#define UI_FAST_LCD_STYLE          1U

static uint8_t g_fonts_ready = 0U;
static lv_font_t g_font_small_main;
static lv_font_t g_font_small_cjk;
static lv_font_t g_font_small_title;
static lv_font_t g_font_title_main;
static lv_font_t g_font_title_small;
static lv_font_t g_font_title_cjk;
static lv_font_t g_font_cjk_main;
static lv_font_t g_font_cjk_small;
static lv_font_t g_font_cjk_title;

static void ui_fonts_ensure_ready(void)
{
    if(g_fonts_ready != 0U) {
        return;
    }

    g_font_small_main = font_cn_14;
    g_font_small_cjk = lv_font_source_han_sans_sc_14_cjk;
    g_font_small_title = font_cn_16;
    g_font_small_main.fallback = &g_font_small_cjk;
    g_font_small_cjk.fallback = &g_font_small_title;
    g_font_small_title.fallback = NULL;

    g_font_title_main = font_cn_16;
    g_font_title_small = font_cn_14;
    g_font_title_cjk = lv_font_source_han_sans_sc_14_cjk;
    g_font_title_main.fallback = &g_font_title_small;
    g_font_title_small.fallback = &g_font_title_cjk;
    g_font_title_cjk.fallback = NULL;

    g_font_cjk_main = lv_font_source_han_sans_sc_14_cjk;
    g_font_cjk_small = font_cn_14;
    g_font_cjk_title = font_cn_16;
    g_font_cjk_main.fallback = &g_font_cjk_small;
    g_font_cjk_small.fallback = &g_font_cjk_title;
    g_font_cjk_title.fallback = NULL;

    g_fonts_ready = 1U;
}

static void anim_bg_opa_cb(void * var, int32_t value)
{
    lv_obj_set_style_bg_opa((lv_obj_t *)var, (lv_opa_t)value, 0);
}

static void start_dot_anim(lv_obj_t * dot)
{
    lv_anim_t anim;

    if(dot == NULL) {
        return;
    }

    lv_anim_init(&anim);
    lv_anim_set_var(&anim, dot);
    lv_anim_set_values(&anim, 90, 255);
    lv_anim_set_exec_cb(&anim, anim_bg_opa_cb);
    lv_anim_set_time(&anim, 720);
    lv_anim_set_playback_time(&anim, 720);
    lv_anim_set_repeat_count(&anim, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&anim);
}

static void nav_disabled_event_cb(lv_event_t * e)
{
    (void)e;
}

bool ui_set_label_text_if_changed(lv_obj_t * label, const char * text)
{
    const char * old_text;

    old_text = lv_label_get_text(label);
    if((old_text != NULL) && (strcmp(old_text, text) == 0)) {
        return false;
    }

    lv_label_set_text(label, text);
    return true;
}

bool ui_set_text_color_if_changed(lv_obj_t * obj, lv_color_t color)
{
    if(lv_color_eq(lv_obj_get_style_text_color(obj, LV_PART_MAIN), color)) {
        return false;
    }

    lv_obj_set_style_text_color(obj, color, 0);
    return true;
}

static void ui_set_bg_color_if_changed(lv_obj_t * obj, lv_color_t color)
{
    if(lv_color_eq(lv_obj_get_style_bg_color(obj, LV_PART_MAIN), color)) {
        return;
    }

    lv_obj_set_style_bg_color(obj, color, 0);
}

static void ui_set_border_color_if_changed(lv_obj_t * obj, lv_color_t color)
{
    if(lv_color_eq(lv_obj_get_style_border_color(obj, LV_PART_MAIN), color)) {
        return;
    }

    lv_obj_set_style_border_color(obj, color, 0);
}

static void ui_set_bg_opa_if_changed(lv_obj_t * obj, lv_opa_t opa)
{
    if(lv_obj_get_style_bg_opa(obj, LV_PART_MAIN) == opa) {
        return;
    }

    lv_obj_set_style_bg_opa(obj, opa, 0);
}

void ui_styles_init(void)
{
    ui_fonts_ensure_ready();
}

void ui_clear_scroll(lv_obj_t * obj)
{
    lv_obj_remove_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
}

void ui_set_hidden(lv_obj_t * obj, bool hidden)
{
    bool is_hidden;

    is_hidden = lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN);
    if(is_hidden == hidden) {
        return;
    }

    if(hidden) {
        lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
    else {
        lv_obj_remove_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

void ui_style_screen(lv_obj_t * obj)
{
    lv_obj_set_style_bg_color(obj, lv_color_hex(UI_COLOR_BG), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    ui_clear_scroll(obj);
}

void ui_style_card(lv_obj_t * obj, lv_coord_t radius)
{
#if UI_FAST_LCD_STYLE
    if(radius > 8) {
        radius = 8;
    }
#endif
    lv_obj_set_style_bg_color(obj, lv_color_hex(UI_COLOR_CARD), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(obj, 1, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(UI_COLOR_HAIRLINE), 0);
    lv_obj_set_style_border_opa(obj, LV_OPA_60, 0);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
#if UI_FAST_LCD_STYLE
    lv_obj_set_style_shadow_width(obj, 0, 0);
    lv_obj_set_style_shadow_opa(obj, LV_OPA_TRANSP, 0);
#else
    lv_obj_set_style_shadow_color(obj, lv_color_hex(UI_COLOR_SHADOW), 0);
    lv_obj_set_style_shadow_width(obj, 12, 0);
    lv_obj_set_style_shadow_spread(obj, 0, 0);
    lv_obj_set_style_shadow_offset_x(obj, 0, 0);
    lv_obj_set_style_shadow_offset_y(obj, 6, 0);
    lv_obj_set_style_shadow_opa(obj, LV_OPA_20, 0);
#endif
    ui_clear_scroll(obj);
}

void ui_style_soft_card(lv_obj_t * obj, lv_coord_t radius)
{
    lv_obj_set_style_bg_color(obj, lv_color_hex(UI_COLOR_PANEL_SOFT), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_shadow_width(obj, 0, 0);
    ui_clear_scroll(obj);
}

void ui_style_primary_button(lv_obj_t * obj, bool enabled)
{
#if UI_FAST_LCD_STYLE
    lv_obj_set_style_radius(obj, 8, 0);
#else
    lv_obj_set_style_radius(obj, 22, 0);
#endif
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_bg_color(obj,
                              enabled ? lv_color_hex(UI_COLOR_PRIMARY) : lv_color_hex(0x9DC2BD),
                              0);
#if UI_FAST_LCD_STYLE
    lv_obj_set_style_bg_grad_dir(obj, LV_GRAD_DIR_NONE, 0);
#else
    lv_obj_set_style_bg_grad_color(obj,
                                   enabled ? lv_color_hex(UI_COLOR_PRIMARY_DEEP) : lv_color_hex(0x86ADA8),
                                   0);
    lv_obj_set_style_bg_grad_dir(obj, LV_GRAD_DIR_VER, 0);
#endif
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
#if UI_FAST_LCD_STYLE
    lv_obj_set_style_shadow_width(obj, 0, 0);
    lv_obj_set_style_shadow_opa(obj, LV_OPA_TRANSP, 0);
#else
    lv_obj_set_style_shadow_color(obj, lv_color_hex(UI_COLOR_PRIMARY_DEEP), 0);
    lv_obj_set_style_shadow_width(obj, enabled ? 18 : 0, 0);
    lv_obj_set_style_shadow_offset_y(obj, 8, 0);
    lv_obj_set_style_shadow_opa(obj, LV_OPA_30, 0);
#endif
    lv_obj_set_style_bg_color(obj,
                              enabled ? lv_color_hex(UI_COLOR_PRIMARY_DEEP) : lv_color_hex(0x86ADA8),
                              LV_STATE_PRESSED);
#if !UI_FAST_LCD_STYLE
    lv_obj_set_style_bg_grad_color(obj,
                                   enabled ? lv_color_hex(UI_COLOR_PRIMARY) : lv_color_hex(0x9DC2BD),
                                   LV_STATE_PRESSED);
#endif
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, LV_STATE_PRESSED);
    ui_clear_scroll(obj);
}

void ui_style_secondary_button(lv_obj_t * obj)
{
    lv_obj_set_style_radius(obj, 14, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(UI_COLOR_CARD), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(obj, 1, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(UI_COLOR_HAIRLINE), 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_shadow_width(obj, 0, 0);
    ui_clear_scroll(obj);
}

void ui_style_ghost_button(lv_obj_t * obj, bool active)
{
    lv_obj_set_style_radius(obj, 0, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(UI_COLOR_CARD), 0);
    lv_obj_set_style_bg_opa(obj, active ? LV_OPA_TRANSP : LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_shadow_width(obj, 0, 0);
    ui_clear_scroll(obj);
}

void ui_style_hairline(lv_obj_t * obj, bool vertical)
{
    lv_obj_set_style_bg_color(obj, lv_color_hex(UI_COLOR_HAIRLINE), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_radius(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_shadow_width(obj, 0, 0);
    if(vertical) {
        lv_obj_set_style_bg_opa(obj, LV_OPA_70, 0);
    }
    else {
        lv_obj_set_style_bg_opa(obj, LV_OPA_60, 0);
    }
    ui_clear_scroll(obj);
}

void ui_apply_text_style(lv_obj_t * label, const lv_font_t * font, uint32_t color)
{
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
}

void ui_create_screen_decor(lv_obj_t * parent)
{
    lv_obj_t * bg_panel;
    lv_obj_t * accent;

    /* 背景：极轻垂直渐变。Dark Med Console 浅色版的视觉重心放在版面节奏，不靠装饰。 */
    bg_panel = lv_obj_create(parent);
    lv_obj_set_size(bg_panel, 480, 320);
    lv_obj_set_pos(bg_panel, 0, 0);
    lv_obj_set_style_bg_color(bg_panel, lv_color_hex(UI_COLOR_BG_TOP), 0);
#if UI_FAST_LCD_STYLE
    lv_obj_set_style_bg_grad_dir(bg_panel, LV_GRAD_DIR_NONE, 0);
#else
    lv_obj_set_style_bg_grad_color(bg_panel, lv_color_hex(UI_COLOR_BG_BOT), 0);
    lv_obj_set_style_bg_grad_dir(bg_panel, LV_GRAD_DIR_VER, 0);
#endif
    lv_obj_set_style_bg_opa(bg_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bg_panel, 0, 0);
    lv_obj_set_style_radius(bg_panel, 0, 0);
    ui_clear_scroll(bg_panel);

    /* 唯一一个 hero 装饰圆：右上角弱青晕，模拟"光源"，不要堆。 */
    if(UI_FAST_LCD_STYLE != 0U) {
        return;
    }

    accent = lv_obj_create(parent);
    lv_obj_set_size(accent, 200, 200);
    lv_obj_set_pos(accent, 320, -90);
    lv_obj_set_style_bg_color(accent, lv_color_hex(UI_COLOR_PRIMARY), 0);
    lv_obj_set_style_bg_opa(accent, LV_OPA_10, 0);
    lv_obj_set_style_border_width(accent, 0, 0);
    lv_obj_set_style_radius(accent, LV_RADIUS_CIRCLE, 0);
    ui_clear_scroll(accent);
}

void ui_create_header(lv_obj_t * parent, const char * tag_text)
{
    lv_obj_t * label;

    label = lv_label_create(parent);
    lv_label_set_text(label, "无创血糖检测");
    ui_apply_text_style(label, ui_font_title(), UI_COLOR_INK);
    lv_obj_set_pos(label, 14, 5);

    label = lv_label_create(parent);
    lv_label_set_text(label, "心血管异常状态检测");
    ui_apply_text_style(label, ui_font_small(), UI_COLOR_MUTED);
    lv_obj_set_pos(label, 14, 24);

    if(tag_text != NULL) {
        label = lv_label_create(parent);
        lv_label_set_text(label, tag_text);
        ui_apply_text_style(label, ui_font_cjk_title(), UI_COLOR_PRIMARY);
        lv_obj_set_pos(label, 258, 12);
    }
}

void ui_create_status_pill(lv_obj_t * parent,
                           ui_status_pill_t * pill,
                           lv_coord_t x,
                           lv_coord_t y,
                           lv_coord_t width)
{
    pill->chip = lv_obj_create(parent);
    lv_obj_set_size(pill->chip, width, 24);
    lv_obj_set_pos(pill->chip, x, y);
    lv_obj_set_style_bg_color(pill->chip, lv_color_hex(UI_COLOR_PRIMARY_GHOST), 0);
    lv_obj_set_style_bg_opa(pill->chip, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(pill->chip, 1, 0);
    lv_obj_set_style_border_color(pill->chip, lv_color_hex(UI_COLOR_PRIMARY), 0);
    lv_obj_set_style_border_opa(pill->chip, LV_OPA_40, 0);
    lv_obj_set_style_radius(pill->chip, 12, 0);
    lv_obj_set_style_pad_all(pill->chip, 0, 0);
    lv_obj_set_style_shadow_width(pill->chip, 0, 0);
    ui_clear_scroll(pill->chip);

    pill->dot = lv_obj_create(pill->chip);
    lv_obj_set_size(pill->dot, 8, 8);
    lv_obj_set_pos(pill->dot, 10, 8);
    lv_obj_set_style_radius(pill->dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(pill->dot, 0, 0);
    lv_obj_set_style_shadow_width(pill->dot, 0, 0);
    ui_clear_scroll(pill->dot);

    pill->label = lv_label_create(pill->chip);
    ui_apply_text_style(pill->label, ui_font_small(), UI_COLOR_INK);
    lv_obj_set_pos(pill->label, 24, 4);

    if(UI_ENABLE_STATUS_DOT_ANIM != 0U) {
        start_dot_anim(pill->dot);
    }
    else {
        lv_obj_set_style_bg_opa(pill->dot, LV_OPA_COVER, 0);
    }
}

void ui_update_status_pill(ui_status_pill_t * pill, const char * text, lv_color_t color)
{
    (void)ui_set_label_text_if_changed(pill->label, text);
    (void)ui_set_text_color_if_changed(pill->label, color);
    ui_set_bg_color_if_changed(pill->dot, color);
    ui_set_border_color_if_changed(pill->chip, color);
}

void ui_create_battery_pill(lv_obj_t * parent,
                            ui_battery_pill_t * pill,
                            lv_coord_t x,
                            lv_coord_t y,
                            lv_coord_t width)
{
    uint32_t i;

    pill->chip = lv_obj_create(parent);
    lv_obj_set_size(pill->chip, width, 24);
    lv_obj_set_pos(pill->chip, x, y);
    lv_obj_set_style_bg_color(pill->chip, lv_color_hex(UI_COLOR_CARD), 0);
    lv_obj_set_style_bg_opa(pill->chip, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(pill->chip, 1, 0);
    lv_obj_set_style_border_color(pill->chip, lv_color_hex(UI_COLOR_HAIRLINE), 0);
    lv_obj_set_style_radius(pill->chip, 12, 0);
    lv_obj_set_style_pad_all(pill->chip, 0, 0);
    lv_obj_set_style_shadow_width(pill->chip, 0, 0);
    ui_clear_scroll(pill->chip);

    pill->label = lv_label_create(pill->chip);
    lv_label_set_text(pill->label, "电量");
    ui_apply_text_style(pill->label, ui_font_small(), UI_COLOR_MUTED);
    lv_obj_set_pos(pill->label, 9, 4);

    pill->body = lv_obj_create(pill->chip);
    lv_obj_set_size(pill->body, 22, 10);
    lv_obj_set_pos(pill->body, width - 30, 7);
    lv_obj_set_style_bg_opa(pill->body, 0, 0);
    lv_obj_set_style_border_width(pill->body, 1, 0);
    lv_obj_set_style_radius(pill->body, 2, 0);
    lv_obj_set_style_shadow_width(pill->body, 0, 0);
    ui_clear_scroll(pill->body);

    pill->tip = lv_obj_create(pill->chip);
    lv_obj_set_size(pill->tip, 3, 5);
    lv_obj_set_pos(pill->tip, width - 8, 9);
    lv_obj_set_style_radius(pill->tip, 1, 0);
    lv_obj_set_style_border_width(pill->tip, 0, 0);
    lv_obj_set_style_shadow_width(pill->tip, 0, 0);
    ui_clear_scroll(pill->tip);

    for(i = 0U; i < 3U; i++) {
        pill->bars[i] = lv_obj_create(pill->body);
        lv_obj_set_size(pill->bars[i], 4, 6);
        lv_obj_set_pos(pill->bars[i], 2 + ((lv_coord_t)i * 6), 2);
        lv_obj_set_style_radius(pill->bars[i], 1, 0);
        lv_obj_set_style_border_width(pill->bars[i], 0, 0);
        lv_obj_set_style_shadow_width(pill->bars[i], 0, 0);
        ui_clear_scroll(pill->bars[i]);
    }
}

void ui_update_battery_pill(ui_battery_pill_t * pill, int percent, bool valid)
{
    uint32_t i;
    uint32_t active_bars;
    lv_color_t color;

    if(valid == false) {
        color = lv_color_hex(UI_COLOR_MUTED);
        active_bars = 0U;
    }
    else if(percent <= 20) {
        color = lv_color_hex(UI_COLOR_RED);
        active_bars = 1U;
    }
    else if(percent <= 55) {
        color = lv_color_hex(UI_COLOR_ORANGE);
        active_bars = 2U;
    }
    else {
        color = lv_color_hex(UI_COLOR_GOOD);
        active_bars = 3U;
    }

    (void)ui_set_text_color_if_changed(pill->label, color);
    ui_set_border_color_if_changed(pill->body, color);
    ui_set_bg_color_if_changed(pill->tip, color);

    for(i = 0U; i < 3U; i++) {
        ui_set_bg_color_if_changed(pill->bars[i],
                                   (i < active_bars) ? color : lv_color_hex(UI_COLOR_HAIRLINE));
        ui_set_bg_opa_if_changed(pill->bars[i], LV_OPA_COVER);
    }
}

void ui_create_nav_bar(lv_obj_t * parent,
                       ui_nav_bar_t * nav,
                       lv_event_cb_t home_cb,
                       lv_event_cb_t ai_cb)
{
    lv_obj_t * top_line;

    /* 底栏 = 整宽 + 顶部 1px hairline + 两个 ghost tab + 各自 active indicator 细线 */
    nav->bar = lv_obj_create(parent);
    lv_obj_set_size(nav->bar, 480, 50);
    lv_obj_set_pos(nav->bar, 0, 270);
    lv_obj_set_style_bg_color(nav->bar, lv_color_hex(UI_COLOR_CARD), 0);
    lv_obj_set_style_bg_opa(nav->bar, LV_OPA_70, 0);
    lv_obj_set_style_border_width(nav->bar, 0, 0);
    lv_obj_set_style_radius(nav->bar, 0, 0);
    lv_obj_set_style_pad_all(nav->bar, 0, 0);
    lv_obj_set_style_shadow_width(nav->bar, 0, 0);
    ui_clear_scroll(nav->bar);

    top_line = lv_obj_create(nav->bar);
    lv_obj_set_size(top_line, 480, 1);
    lv_obj_set_pos(top_line, 0, 0);
    ui_style_hairline(top_line, false);

    nav->home_btn = lv_button_create(nav->bar);
    lv_obj_set_size(nav->home_btn, 240, 50);
    lv_obj_set_pos(nav->home_btn, 0, 0);
    lv_obj_set_ext_click_area(nav->home_btn, 22);
    ui_style_ghost_button(nav->home_btn, true);
    if(home_cb != NULL) {
        lv_obj_add_event_cb(nav->home_btn, home_cb, LV_EVENT_PRESSED, NULL);
    }
    else {
        lv_obj_add_event_cb(nav->home_btn, nav_disabled_event_cb, LV_EVENT_PRESSED, NULL);
    }
    ui_clear_scroll(nav->home_btn);

    nav->home_label = lv_label_create(nav->home_btn);
    ui_apply_text_style(nav->home_label, ui_font_title(), UI_COLOR_INK);
    lv_obj_center(nav->home_label);

    nav->home_indicator = lv_obj_create(nav->bar);
    lv_obj_set_size(nav->home_indicator, 64, 3);
    lv_obj_set_pos(nav->home_indicator, 88, 1);
    lv_obj_set_style_bg_color(nav->home_indicator, lv_color_hex(UI_COLOR_PRIMARY), 0);
    lv_obj_set_style_bg_opa(nav->home_indicator, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(nav->home_indicator, 0, 0);
    lv_obj_set_style_radius(nav->home_indicator, 2, 0);
    lv_obj_set_style_shadow_width(nav->home_indicator, 0, 0);
    ui_clear_scroll(nav->home_indicator);

    nav->ai_btn = lv_button_create(nav->bar);
    lv_obj_set_size(nav->ai_btn, 240, 50);
    lv_obj_set_pos(nav->ai_btn, 240, 0);
    lv_obj_set_ext_click_area(nav->ai_btn, 22);
    ui_style_ghost_button(nav->ai_btn, false);
    if(ai_cb != NULL) {
        lv_obj_add_event_cb(nav->ai_btn, ai_cb, LV_EVENT_PRESSED, NULL);
    }
    else {
        lv_obj_add_event_cb(nav->ai_btn, nav_disabled_event_cb, LV_EVENT_PRESSED, NULL);
    }
    ui_clear_scroll(nav->ai_btn);

    nav->ai_label = lv_label_create(nav->ai_btn);
    ui_apply_text_style(nav->ai_label, ui_font_cjk_title(), UI_COLOR_MUTED);
    lv_obj_center(nav->ai_label);

    nav->ai_indicator = lv_obj_create(nav->bar);
    lv_obj_set_size(nav->ai_indicator, 64, 3);
    lv_obj_set_pos(nav->ai_indicator, 328, 1);
    lv_obj_set_style_bg_color(nav->ai_indicator, lv_color_hex(UI_COLOR_PRIMARY), 0);
    lv_obj_set_style_bg_opa(nav->ai_indicator, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(nav->ai_indicator, 0, 0);
    lv_obj_set_style_radius(nav->ai_indicator, 2, 0);
    lv_obj_set_style_shadow_width(nav->ai_indicator, 0, 0);
    ui_clear_scroll(nav->ai_indicator);
}

void ui_update_nav_bar(ui_nav_bar_t * nav, bool home_active)
{
    (void)ui_set_label_text_if_changed(nav->home_label, "主页/测量");
    (void)ui_set_label_text_if_changed(nav->ai_label, "AI分析报告");

    if(home_active) {
        (void)ui_set_text_color_if_changed(nav->home_label, lv_color_hex(UI_COLOR_INK));
        (void)ui_set_text_color_if_changed(nav->ai_label, lv_color_hex(UI_COLOR_MUTED));
        ui_set_hidden(nav->home_indicator, false);
        ui_set_hidden(nav->ai_indicator, true);
    }
    else {
        (void)ui_set_text_color_if_changed(nav->home_label, lv_color_hex(UI_COLOR_MUTED));
        (void)ui_set_text_color_if_changed(nav->ai_label, lv_color_hex(UI_COLOR_INK));
        ui_set_hidden(nav->home_indicator, true);
        ui_set_hidden(nav->ai_indicator, false);
    }
}

void ui_format_tenths(char * buf, size_t buf_size, int value_tenths)
{
    int whole = value_tenths / 10;
    int frac = value_tenths % 10;

    if(frac < 0) {
        frac = -frac;
    }

    (void)snprintf(buf, buf_size, "%d.%d", whole, frac);
}

const lv_font_t * ui_font_small(void)
{
    ui_fonts_ensure_ready();
    return &g_font_small_main;
}

const lv_font_t * ui_font_cjk_small(void)
{
    ui_fonts_ensure_ready();
    return &g_font_cjk_main;
}

const lv_font_t * ui_font_cjk_title(void)
{
    ui_fonts_ensure_ready();
    return &g_font_cjk_main;
}

const lv_font_t * ui_font_title(void)
{
    ui_fonts_ensure_ready();
    return &g_font_title_main;
}

const lv_font_t * ui_font_number(void)
{
    return &lv_font_montserrat_24;
}
