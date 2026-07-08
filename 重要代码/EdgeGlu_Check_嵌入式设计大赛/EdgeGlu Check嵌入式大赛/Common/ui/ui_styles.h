#ifndef UI_STYLES_H
#define UI_STYLES_H

#include <stdbool.h>
#include <stddef.h>

#include "lvgl.h"

/* ============================================================
 * Light Med Console palette
 *  - 浅色青绿医疗主题（与项目原品牌色贴合）
 *  - 高级感来自版面节奏、留白、极细分隔线，不靠厚阴影/重圆角
 *  - 主青绿 0x00A99D 与现有比赛 UI 完全一致，颜色稳定路径不动
 * ============================================================ */

#define UI_COLOR_BG           0xEFFAF8U
#define UI_COLOR_BG_TOP       0xF7FEFCU
#define UI_COLOR_BG_BOT       0xDFF1ECU
#define UI_COLOR_CARD         0xFFFFFFU
#define UI_COLOR_CARD_GRAD    0xF6FCFAU
#define UI_COLOR_PANEL        0xF7FCFCU
#define UI_COLOR_PANEL_SOFT   0xEAF7F5U
#define UI_COLOR_HAIRLINE     0xC8E0DCU
#define UI_COLOR_BORDER       0xD8EEEEU
#define UI_COLOR_DIVIDER      0xDDEEEAU

#define UI_COLOR_TEXT         0x0E2A33U
#define UI_COLOR_INK          0x173B43U
#define UI_COLOR_MUTED        0x6D8790U
#define UI_COLOR_DIM          0x9DB3B8U

#define UI_COLOR_PRIMARY      0x00A99DU
#define UI_COLOR_PRIMARY_DEEP 0x007F77U
#define UI_COLOR_PRIMARY_SOFT 0xD5F4F1U
#define UI_COLOR_PRIMARY_GHOST 0xE6F7F5U

#define UI_COLOR_RING_TRACK   0xE3F1EFU

#define UI_COLOR_BLUE         0x1E88E5U
#define UI_COLOR_BLUE_DEEP    0x0F5FB6U
#define UI_COLOR_ORANGE       0xFF8A1CU
#define UI_COLOR_RED          0xEF4B55U
#define UI_COLOR_GOOD         0x2DBE4CU
#define UI_COLOR_SHADOW       0x9FCFC8U

typedef struct {
    lv_obj_t * chip;
    lv_obj_t * dot;
    lv_obj_t * label;
} ui_status_pill_t;

typedef struct {
    lv_obj_t * chip;
    lv_obj_t * label;
    lv_obj_t * body;
    lv_obj_t * tip;
    lv_obj_t * bars[3];
} ui_battery_pill_t;

typedef struct {
    lv_obj_t * bar;
    lv_obj_t * home_btn;
    lv_obj_t * home_label;
    lv_obj_t * home_indicator;
    lv_obj_t * ai_btn;
    lv_obj_t * ai_label;
    lv_obj_t * ai_indicator;
} ui_nav_bar_t;

void ui_styles_init(void);
void ui_clear_scroll(lv_obj_t * obj);
void ui_set_hidden(lv_obj_t * obj, bool hidden);
bool ui_set_label_text_if_changed(lv_obj_t * label, const char * text);
bool ui_set_text_color_if_changed(lv_obj_t * obj, lv_color_t color);

void ui_style_screen(lv_obj_t * obj);
void ui_style_card(lv_obj_t * obj, lv_coord_t radius);
void ui_style_soft_card(lv_obj_t * obj, lv_coord_t radius);
void ui_style_primary_button(lv_obj_t * obj, bool enabled);
void ui_style_secondary_button(lv_obj_t * obj);
void ui_style_ghost_button(lv_obj_t * obj, bool active);
void ui_style_hairline(lv_obj_t * obj, bool vertical);

void ui_apply_text_style(lv_obj_t * label, const lv_font_t * font, uint32_t color);

void ui_create_screen_decor(lv_obj_t * parent);
void ui_create_header(lv_obj_t * parent, const char * tag_text);

void ui_create_status_pill(lv_obj_t * parent,
                           ui_status_pill_t * pill,
                           lv_coord_t x,
                           lv_coord_t y,
                           lv_coord_t width);
void ui_update_status_pill(ui_status_pill_t * pill, const char * text, lv_color_t color);

void ui_create_battery_pill(lv_obj_t * parent,
                            ui_battery_pill_t * pill,
                            lv_coord_t x,
                            lv_coord_t y,
                            lv_coord_t width);
void ui_update_battery_pill(ui_battery_pill_t * pill, int percent, bool valid);

void ui_create_nav_bar(lv_obj_t * parent,
                       ui_nav_bar_t * nav,
                       lv_event_cb_t home_cb,
                       lv_event_cb_t ai_cb);
void ui_update_nav_bar(ui_nav_bar_t * nav, bool home_active);

void ui_format_tenths(char * buf, size_t buf_size, int value_tenths);

const lv_font_t * ui_font_cjk_small(void);
const lv_font_t * ui_font_cjk_title(void);
const lv_font_t * ui_font_small(void);
const lv_font_t * ui_font_title(void);
const lv_font_t * ui_font_number(void);

#endif /* UI_STYLES_H */
