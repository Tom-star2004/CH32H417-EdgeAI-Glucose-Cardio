#include "ui_ai.h"

#include <stdio.h>

#include "ui_styles.h"

#define UI_AI_CONTENT_W   480
#define UI_AI_CONTENT_H   226

typedef struct {
    lv_obj_t * label;
    lv_obj_t * value;
} ui_ai_summary_row_t;

static lv_obj_t * g_page;
static lv_obj_t * g_ai_card;
static lv_obj_t * g_ai_kicker;
static lv_obj_t * g_ai_title;
static lv_obj_t * g_reply_bubble;
static lv_obj_t * g_reply_label;
static lv_obj_t * g_level_chip;
static lv_obj_t * g_level_label;
static lv_obj_t * g_hint_label;
static lv_obj_t * g_sync_label;

static lv_obj_t * g_summary_card;
static lv_obj_t * g_summary_kicker;
static lv_obj_t * g_summary_title;
static ui_ai_summary_row_t g_summary_rows[4];

static void create_summary_row(ui_ai_summary_row_t * row,
                               lv_obj_t * parent,
                               lv_coord_t y,
                               const char * label_text)
{
    row->label = lv_label_create(parent);
    lv_label_set_text(row->label, label_text);
    ui_apply_text_style(row->label, ui_font_small(), UI_COLOR_MUTED);
    lv_obj_set_pos(row->label, 16, y);

    row->value = lv_label_create(parent);
    ui_apply_text_style(row->value, ui_font_small(), UI_COLOR_INK);
    lv_obj_align(row->value, LV_ALIGN_TOP_RIGHT, -16, y);
}

void ui_ai_create(lv_obj_t * parent,
                  lv_event_cb_t nav_home_cb,
                  lv_event_cb_t quick_cb,
                  lv_event_cb_t send_cb)
{
    /* 顶栏 / 底栏由 ui.c shell 提供，nav_home_cb 不再使用 */
    (void)nav_home_cb;
    (void)quick_cb;
    (void)send_cb;

    g_page = lv_obj_create(parent);
    lv_obj_set_size(g_page, UI_AI_CONTENT_W, UI_AI_CONTENT_H);
    lv_obj_set_pos(g_page, 0, 0);
    lv_obj_set_style_bg_opa(g_page, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(g_page, 0, 0);
    lv_obj_set_style_pad_all(g_page, 0, 0);
    lv_obj_set_style_shadow_width(g_page, 0, 0);
    ui_clear_scroll(g_page);

    /* 左：AI 主卡 */
    g_ai_card = lv_obj_create(g_page);
    lv_obj_set_size(g_ai_card, 296, 210);
    lv_obj_set_pos(g_ai_card, 12, 6);
    ui_style_card(g_ai_card, 18);

    g_ai_kicker = lv_label_create(g_ai_card);
    lv_label_set_text(g_ai_kicker, "AI ANALYSIS");
    ui_apply_text_style(g_ai_kicker, ui_font_small(), UI_COLOR_DIM);
    lv_obj_set_pos(g_ai_kicker, 18, 12);

    g_ai_title = lv_label_create(g_ai_card);
    lv_label_set_text(g_ai_title, "AI分析报告");
    ui_apply_text_style(g_ai_title, ui_font_cjk_title(), UI_COLOR_INK);
    lv_obj_set_pos(g_ai_title, 18, 28);

    g_reply_bubble = lv_obj_create(g_ai_card);
    lv_obj_set_size(g_reply_bubble, 264, 92);
    lv_obj_set_pos(g_reply_bubble, 16, 54);
    lv_obj_set_style_bg_color(g_reply_bubble, lv_color_hex(UI_COLOR_PRIMARY_GHOST), 0);
    lv_obj_set_style_bg_opa(g_reply_bubble, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_reply_bubble, 1, 0);
    lv_obj_set_style_border_color(g_reply_bubble, lv_color_hex(UI_COLOR_PRIMARY), 0);
    lv_obj_set_style_border_opa(g_reply_bubble, LV_OPA_30, 0);
    lv_obj_set_style_radius(g_reply_bubble, 14, 0);
    lv_obj_set_style_pad_all(g_reply_bubble, 0, 0);
    lv_obj_set_style_shadow_width(g_reply_bubble, 0, 0);
    ui_clear_scroll(g_reply_bubble);

    g_reply_label = lv_label_create(g_reply_bubble);
    ui_apply_text_style(g_reply_label, ui_font_small(), UI_COLOR_INK);
    lv_obj_set_size(g_reply_label, 244, LV_SIZE_CONTENT);
    lv_obj_set_pos(g_reply_label, 12, 15);
    lv_label_set_long_mode(g_reply_label, LV_LABEL_LONG_WRAP);

    g_level_chip = lv_obj_create(g_ai_card);
    lv_obj_set_size(g_level_chip, 84, 26);
    lv_obj_set_pos(g_level_chip, 16, 154);
    lv_obj_set_style_bg_opa(g_level_chip, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(g_level_chip, 0, 0);
    lv_obj_set_style_radius(g_level_chip, 13, 0);
    lv_obj_set_style_shadow_width(g_level_chip, 0, 0);
    ui_clear_scroll(g_level_chip);

    g_level_label = lv_label_create(g_level_chip);
    ui_apply_text_style(g_level_label, ui_font_small(), UI_COLOR_CARD);
    lv_obj_center(g_level_label);

    g_sync_label = lv_label_create(g_ai_card);
    lv_label_set_text(g_sync_label, "已同步");
    ui_apply_text_style(g_sync_label, ui_font_small(), UI_COLOR_MUTED);
    lv_obj_set_pos(g_sync_label, 116, 160);

    g_hint_label = lv_label_create(g_ai_card);
    lv_label_set_text(g_hint_label, "完整建议请看APP");
    ui_apply_text_style(g_hint_label, ui_font_small(), UI_COLOR_DIM);
    lv_obj_set_pos(g_hint_label, 18, 188);

    /* 右：测量结果汇总卡 */
    g_summary_card = lv_obj_create(g_page);
    lv_obj_set_size(g_summary_card, 152, 210);
    lv_obj_set_pos(g_summary_card, 316, 6);
    ui_style_card(g_summary_card, 18);

    g_summary_kicker = lv_label_create(g_summary_card);
    lv_label_set_text(g_summary_kicker, "SUMMARY");
    ui_apply_text_style(g_summary_kicker, ui_font_small(), UI_COLOR_DIM);
    lv_obj_set_pos(g_summary_kicker, 16, 12);

    g_summary_title = lv_label_create(g_summary_card);
    lv_label_set_text(g_summary_title, "测量结果");
    ui_apply_text_style(g_summary_title, ui_font_title(), UI_COLOR_INK);
    lv_obj_set_pos(g_summary_title, 16, 28);

    create_summary_row(&g_summary_rows[0], g_summary_card, 64,  "心率");
    create_summary_row(&g_summary_rows[1], g_summary_card, 100, "血氧");
    create_summary_row(&g_summary_rows[2], g_summary_card, 136, "温度");
    create_summary_row(&g_summary_rows[3], g_summary_card, 172, "湿度");
}

void ui_ai_show(bool show)
{
    ui_set_hidden(g_page, show == false);
    if(show) {
        lv_obj_move_foreground(g_page);
        lv_obj_invalidate(g_page);
    }
}

void ui_ai_render(ui_state_t state,
                  const ui_measurement_t * measurement,
                  const char * status_text,
                  lv_color_t status_color,
                  const char * reply_text,
                  int advice_level)
{
    char buf[18];
    uint32_t level_color = UI_COLOR_PRIMARY;
    const char * level_text = "正常";

    /* 顶栏 status / battery 由 shell 集中更新 */
    (void)state;
    (void)status_text;
    (void)status_color;

    lv_label_set_text(g_reply_label, reply_text);
    if(advice_level >= 2) {
        level_color = UI_COLOR_RED;
        level_text = "告警";
    }
    else if(advice_level == 1) {
        level_color = UI_COLOR_ORANGE;
        level_text = "关注";
    }
    lv_obj_set_style_bg_color(g_level_chip, lv_color_hex(level_color), 0);
    lv_label_set_text(g_level_label, level_text);

    if(measurement->heart_rate_valid != 0U) {
        (void)snprintf(buf, sizeof(buf), "%d bpm", measurement->heart_rate);
        lv_label_set_text(g_summary_rows[0].value, buf);
    }
    else {
        lv_label_set_text(g_summary_rows[0].value, "--");
    }
    lv_obj_set_style_text_color(g_summary_rows[0].value, lv_color_hex(UI_COLOR_BLUE), 0);

    if(measurement->blood_oxygen_valid != 0U) {
        (void)snprintf(buf, sizeof(buf), "%d %%", measurement->blood_oxygen);
        lv_label_set_text(g_summary_rows[1].value, buf);
    }
    else {
        lv_label_set_text(g_summary_rows[1].value, "--");
    }
    lv_obj_set_style_text_color(g_summary_rows[1].value, lv_color_hex(UI_COLOR_BLUE), 0);

    if(measurement->temperature_valid != 0U) {
        ui_format_tenths(buf, sizeof(buf), measurement->temperature_tenths);
        lv_label_set_text_fmt(g_summary_rows[2].value, "%s C", buf);
    }
    else {
        lv_label_set_text(g_summary_rows[2].value, "--");
    }
    lv_obj_set_style_text_color(g_summary_rows[2].value, lv_color_hex(UI_COLOR_ORANGE), 0);

    if(measurement->humidity_valid != 0U) {
        (void)snprintf(buf, sizeof(buf), "%d %%", measurement->humidity);
        lv_label_set_text(g_summary_rows[3].value, buf);
    }
    else {
        lv_label_set_text(g_summary_rows[3].value, "--");
    }
    lv_obj_set_style_text_color(g_summary_rows[3].value, lv_color_hex(UI_COLOR_RED), 0);
}
