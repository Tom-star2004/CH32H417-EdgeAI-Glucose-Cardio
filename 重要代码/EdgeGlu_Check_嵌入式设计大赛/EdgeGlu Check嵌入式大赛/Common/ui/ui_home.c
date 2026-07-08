#include "ui_home.h"

#include <stdio.h>

#include "ui.h"
#include "ui_styles.h"

#define UI_HOME_CONTENT_W   480
#define UI_HOME_CONTENT_H   226

typedef struct {
    lv_obj_t * card;
    lv_obj_t * accent;
    lv_obj_t * kicker;
    lv_obj_t * label;
    lv_obj_t * value;
    lv_obj_t * unit;
} ui_metric_card_t;

static lv_obj_t * g_page;
static lv_obj_t * g_glucose_card;
static lv_obj_t * g_glucose_kicker;
static lv_obj_t * g_glucose_label;
static lv_obj_t * g_glucose_unit_top;
static lv_obj_t * g_glucose_arc;
static lv_obj_t * g_glucose_value;
static lv_obj_t * g_glucose_state;
static lv_obj_t * g_start_btn;
static lv_obj_t * g_start_label;
static uint8_t g_start_button_enabled = 0xFFU;

static ui_metric_card_t g_metric_cards[4];

static lv_color_t glucose_color(int glucose_tenths)
{
    if(glucose_tenths < UI_GLUCOSE_NORMAL_LOW_TENTHS) {
        return lv_color_hex(UI_COLOR_ORANGE);
    }
    if(glucose_tenths > UI_GLUCOSE_NORMAL_HIGH_TENTHS) {
        return lv_color_hex(UI_COLOR_RED);
    }
    return lv_color_hex(UI_COLOR_PRIMARY);
}

static int glucose_ring_value(int glucose_tenths)
{
    int value;

    if(glucose_tenths <= 20) {
        return 32;
    }
    if(glucose_tenths >= 250) {
        return 98;
    }

    value = 32 + ((glucose_tenths - 20) * 66 / 230);
    if(value < 32) {
        value = 32;
    }
    if(value > 98) {
        value = 98;
    }
    return value;
}

static void set_arc_color_if_changed(lv_obj_t * obj, lv_color_t color)
{
    if(lv_color_eq(lv_obj_get_style_arc_color(obj, LV_PART_INDICATOR), color)) {
        return;
    }

    lv_obj_set_style_arc_color(obj, color, LV_PART_INDICATOR);
}

static void create_metric_card(ui_metric_card_t * card,
                               lv_obj_t * parent,
                               lv_coord_t x,
                               lv_coord_t y,
                               const char * kicker_text,
                               const char * label_text,
                               const char * unit_text,
                               uint32_t accent)
{
    card->card = lv_obj_create(parent);
    lv_obj_set_size(card->card, 86, 100);
    lv_obj_set_pos(card->card, x, y);
    ui_style_card(card->card, 14);

    /* 左侧极细色条作为指标 accent，比 icon 圆更克制、更专业 */
    card->accent = lv_obj_create(card->card);
    lv_obj_set_size(card->accent, 3, 18);
    lv_obj_set_pos(card->accent, 10, 12);
    lv_obj_set_style_bg_color(card->accent, lv_color_hex(accent), 0);
    lv_obj_set_style_bg_opa(card->accent, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card->accent, 0, 0);
    lv_obj_set_style_radius(card->accent, 2, 0);
    lv_obj_set_style_shadow_width(card->accent, 0, 0);
    ui_clear_scroll(card->accent);

    card->kicker = lv_label_create(card->card);
    lv_label_set_text(card->kicker, kicker_text);
    ui_apply_text_style(card->kicker, ui_font_small(), UI_COLOR_DIM);
    lv_obj_set_pos(card->kicker, 19, 10);

    card->label = lv_label_create(card->card);
    lv_label_set_text(card->label, label_text);
    ui_apply_text_style(card->label, ui_font_small(), UI_COLOR_MUTED);
    lv_obj_set_pos(card->label, 19, 26);

    card->value = lv_label_create(card->card);
    lv_label_set_text(card->value, "--");
    ui_apply_text_style(card->value, ui_font_number(), UI_COLOR_INK);
    lv_obj_set_pos(card->value, 14, 46);

    card->unit = lv_label_create(card->card);
    lv_label_set_text(card->unit, unit_text);
    ui_apply_text_style(card->unit, ui_font_small(), UI_COLOR_MUTED);
    lv_obj_set_pos(card->unit, 14, 78);
}

static void set_metric_value(ui_metric_card_t * card,
                             int value,
                             bool valid,
                             bool use_tenths,
                             const char * empty_text,
                             lv_color_t color)
{
    char buf[16];

    if(!valid) {
        (void)ui_set_label_text_if_changed(card->value, empty_text);
    }
    else if(use_tenths) {
        ui_format_tenths(buf, sizeof(buf), value);
        (void)ui_set_label_text_if_changed(card->value, buf);
    }
    else {
        (void)snprintf(buf, sizeof(buf), "%d", value);
        (void)ui_set_label_text_if_changed(card->value, buf);
    }
    (void)ui_set_text_color_if_changed(card->value, color);
}

void ui_home_create(lv_obj_t * parent, lv_event_cb_t start_cb, lv_event_cb_t nav_ai_cb)
{
    /* 顶栏 / 底栏由 ui.c shell 提供，nav_ai_cb 不再使用 */
    (void)nav_ai_cb;

    g_page = lv_obj_create(parent);
    lv_obj_set_size(g_page, UI_HOME_CONTENT_W, UI_HOME_CONTENT_H);
    lv_obj_set_pos(g_page, 0, 0);
    lv_obj_set_style_bg_opa(g_page, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_page, 0, 0);
    lv_obj_set_style_pad_all(g_page, 0, 0);
    lv_obj_set_style_shadow_width(g_page, 0, 0);
    ui_clear_scroll(g_page);

    /* === 血糖 hero 卡 === */
    g_glucose_card = lv_obj_create(g_page);
    lv_obj_set_size(g_glucose_card, 280, 210);
    lv_obj_set_pos(g_glucose_card, 12, 6);
    ui_style_card(g_glucose_card, 18);
    lv_obj_add_flag(g_glucose_card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(g_glucose_card, 16);
    lv_obj_add_event_cb(g_glucose_card, start_cb, LV_EVENT_PRESSED, NULL);

    g_glucose_kicker = lv_label_create(g_glucose_card);
    lv_label_set_text(g_glucose_kicker, "GLUCOSE");
    ui_apply_text_style(g_glucose_kicker, ui_font_small(), UI_COLOR_DIM);
    lv_obj_set_pos(g_glucose_kicker, 22, 12);

    g_glucose_label = lv_label_create(g_glucose_card);
    lv_label_set_text(g_glucose_label, "血糖");
    ui_apply_text_style(g_glucose_label, ui_font_title(), UI_COLOR_INK);
    lv_obj_set_pos(g_glucose_label, 22, 28);

    g_glucose_unit_top = lv_label_create(g_glucose_card);
    lv_label_set_text(g_glucose_unit_top, "mmol/L");
    ui_apply_text_style(g_glucose_unit_top, ui_font_small(), UI_COLOR_MUTED);
    lv_obj_set_pos(g_glucose_unit_top, 200, 30);

    g_glucose_arc = lv_arc_create(g_glucose_card);
    lv_obj_set_size(g_glucose_arc, 104, 104);
    lv_obj_set_pos(g_glucose_arc, 88, 50);
    lv_obj_remove_flag(g_glucose_arc, LV_OBJ_FLAG_CLICKABLE);
    ui_clear_scroll(g_glucose_arc);
    lv_obj_set_style_bg_opa(g_glucose_arc, 0, 0);
    lv_obj_set_style_border_width(g_glucose_arc, 0, 0);
    lv_obj_set_style_arc_width(g_glucose_arc, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g_glucose_arc, 12, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(g_glucose_arc, true, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(g_glucose_arc, true, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g_glucose_arc, lv_color_hex(UI_COLOR_RING_TRACK), LV_PART_MAIN);
    lv_obj_set_style_arc_color(g_glucose_arc, lv_color_hex(UI_COLOR_PRIMARY), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(g_glucose_arc, 0, LV_PART_KNOB);
    lv_obj_set_style_border_width(g_glucose_arc, 0, LV_PART_KNOB);
    lv_arc_set_range(g_glucose_arc, 0, 100);
    lv_arc_set_bg_angles(g_glucose_arc, 0, 360);
    lv_arc_set_rotation(g_glucose_arc, 270);

    g_glucose_value = lv_label_create(g_glucose_card);
    ui_apply_text_style(g_glucose_value, ui_font_number(), UI_COLOR_INK);

    g_glucose_state = lv_label_create(g_glucose_card);
    ui_apply_text_style(g_glucose_state, ui_font_small(), UI_COLOR_PRIMARY);

    g_start_btn = lv_button_create(g_glucose_card);
    lv_obj_set_size(g_start_btn, 240, 30);
    lv_obj_set_pos(g_start_btn, 20, 172);
    lv_obj_set_ext_click_area(g_start_btn, 24);
    ui_style_primary_button(g_start_btn, true);
    lv_obj_add_event_cb(g_start_btn, start_cb, LV_EVENT_PRESSED, NULL);

    g_start_label = lv_label_create(g_start_btn);
    ui_apply_text_style(g_start_label, ui_font_title(), UI_COLOR_CARD);
    lv_obj_center(g_start_label);
    g_start_button_enabled = 0xFFU;

    /* === 4 个右栏指标卡 === */
    create_metric_card(&g_metric_cards[0], g_page, 304, 6,   "HR",   "心率", "bpm", UI_COLOR_BLUE);
    create_metric_card(&g_metric_cards[1], g_page, 392, 6,   "SPO2", "血氧", "%",   UI_COLOR_BLUE);
    create_metric_card(&g_metric_cards[2], g_page, 304, 116, "TEMP", "温度", "C",   UI_COLOR_ORANGE);
    create_metric_card(&g_metric_cards[3], g_page, 392, 116, "RH",   "湿度", "%",   UI_COLOR_RED);
}

void ui_home_show(bool show)
{
    ui_set_hidden(g_page, show == false);
    if(show) {
        lv_obj_move_foreground(g_page);
        lv_obj_invalidate(g_page);
    }
}

void ui_home_render(ui_state_t state,
                    const ui_measurement_t * measurement,
                    const char * status_text,
                    lv_color_t status_color)
{
    char value_buf[20];
    lv_color_t ring_color = lv_color_hex(UI_COLOR_PRIMARY);
    const char * state_text = "请放手指";
    const char * button_text = "开始测量";
    int ring_value = 75;
    int progress = measurement->glucose_progress;
    bool button_enabled = true;
    bool glucose_value_changed = false;
    bool glucose_state_changed = false;

    /* 顶栏 status / battery 由 shell 集中更新 */
    (void)status_text;
    (void)status_color;

    set_metric_value(&g_metric_cards[0],
                     measurement->heart_rate,
                     measurement->heart_rate_valid != 0U,
                     false,
                     "--",
                     lv_color_hex(UI_COLOR_BLUE));
    set_metric_value(&g_metric_cards[1],
                     measurement->blood_oxygen,
                     measurement->blood_oxygen_valid != 0U,
                     false,
                     "--",
                     lv_color_hex(UI_COLOR_BLUE));
    set_metric_value(&g_metric_cards[2],
                     measurement->temperature_tenths,
                     measurement->temperature_valid != 0U,
                     true,
                     "--.-",
                     lv_color_hex(UI_COLOR_ORANGE));
    set_metric_value(&g_metric_cards[3],
                     measurement->humidity,
                     measurement->humidity_valid != 0U,
                     false,
                     "--",
                     lv_color_hex(UI_COLOR_RED));

    if(state == UI_STATE_MEASURING) {
        if(progress <= 0) {
            progress = 68;
        }
        ring_value = progress;
        button_text = "测量中";
        button_enabled = false;
        state_text = "测量中";

        (void)snprintf(value_buf, sizeof(value_buf), "%d%%", progress);
        glucose_value_changed = ui_set_label_text_if_changed(g_glucose_value, value_buf);
        glucose_value_changed = ui_set_text_color_if_changed(g_glucose_value,
                                                             lv_color_hex(UI_COLOR_PRIMARY)) ||
                                glucose_value_changed;
    }
    else if(state == UI_STATE_PREPARING) {
        ring_value = 48;
        ring_color = lv_color_hex(UI_COLOR_ORANGE);
        state_text = "准备中";
        button_text = "锁定中";
        button_enabled = false;

        glucose_value_changed = ui_set_label_text_if_changed(g_glucose_value, "--.--");
        glucose_value_changed = ui_set_text_color_if_changed(g_glucose_value,
                                                             lv_color_hex(UI_COLOR_INK)) ||
                                glucose_value_changed;
    }
    else if((measurement->glucose_valid != 0U) && (measurement->glucose_revealed != 0U)) {
        ring_color = glucose_color(measurement->glucose_tenths);
        ring_value = glucose_ring_value(measurement->glucose_tenths);
        state_text = (measurement->glucose_tenths < UI_GLUCOSE_NORMAL_LOW_TENTHS) ? "偏低" :
                     (measurement->glucose_tenths > UI_GLUCOSE_NORMAL_HIGH_TENTHS) ? "偏高" : "正常";
        button_text = "隐藏结果";

        ui_format_tenths(value_buf, sizeof(value_buf), measurement->glucose_tenths);
        glucose_value_changed = ui_set_label_text_if_changed(g_glucose_value, value_buf);
        glucose_value_changed = ui_set_text_color_if_changed(g_glucose_value, ring_color) ||
                                glucose_value_changed;
    }
    else if(measurement->glucose_valid != 0U) {
        ring_value = 78;
        state_text = "结果缓存";
        button_text = "显示结果";

        glucose_value_changed = ui_set_label_text_if_changed(g_glucose_value, "--.--");
        glucose_value_changed = ui_set_text_color_if_changed(g_glucose_value,
                                                             lv_color_hex(UI_COLOR_INK)) ||
                                glucose_value_changed;
    }
    else if(state == UI_STATE_ERROR) {
        ring_color = lv_color_hex(UI_COLOR_RED);
        ring_value = 40;
        state_text = "请重试";
        button_text = "重新测量";

        glucose_value_changed = ui_set_label_text_if_changed(g_glucose_value, "--.--");
        glucose_value_changed = ui_set_text_color_if_changed(g_glucose_value,
                                                             lv_color_hex(UI_COLOR_INK)) ||
                                glucose_value_changed;
    }
    else {
        glucose_value_changed = ui_set_label_text_if_changed(g_glucose_value, "--.--");
        glucose_value_changed = ui_set_text_color_if_changed(g_glucose_value,
                                                             lv_color_hex(UI_COLOR_INK)) ||
                                glucose_value_changed;
    }

    set_arc_color_if_changed(g_glucose_arc, ring_color);
    lv_arc_set_value(g_glucose_arc, ring_value);

    glucose_state_changed = ui_set_label_text_if_changed(g_glucose_state, state_text);
    glucose_state_changed = ui_set_text_color_if_changed(g_glucose_state, ring_color) ||
                            glucose_state_changed;

    /* 圆环内文字与下方状态行用 align_to 自动对齐 */
    if(glucose_value_changed) {
        lv_obj_align_to(g_glucose_value, g_glucose_arc, LV_ALIGN_CENTER, 0, -2);
    }
    if(glucose_state_changed) {
        lv_obj_align_to(g_glucose_state, g_glucose_arc, LV_ALIGN_OUT_BOTTOM_MID, 0, 2);
    }

    if(g_start_button_enabled != (uint8_t)button_enabled) {
        ui_style_primary_button(g_start_btn, button_enabled);
        g_start_button_enabled = (uint8_t)button_enabled;
    }
    (void)ui_set_label_text_if_changed(g_start_label, button_text);
}
