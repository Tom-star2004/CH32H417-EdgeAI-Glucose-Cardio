#ifndef LV_CONF_H
#define LV_CONF_H

/* R4.0 撤回：RGB888 直发在 V5F + UI_RAM 跨核场景下更慢且出现马赛克，回到 16bit RGB565。 */
#define LV_COLOR_DEPTH                      16
#define LV_MEM_SIZE                         (128U * 1024U)
#define LV_DEF_REFR_PERIOD                  16
#define LV_DPI_DEF                          130

#define LV_DRAW_SW_SUPPORT_RGB565           1
#define LV_DRAW_SW_SUPPORT_RGB565_SWAPPED   0
#define LV_DRAW_SW_SUPPORT_RGB565A8         0
#define LV_DRAW_SW_SUPPORT_RGB888           0
#define LV_DRAW_SW_SUPPORT_XRGB8888         0
#define LV_DRAW_SW_SUPPORT_ARGB8888         0
#define LV_DRAW_SW_SUPPORT_ARGB8888_PREMULTIPLIED 0
#define LV_DRAW_SW_SUPPORT_L8               0
#define LV_DRAW_SW_SUPPORT_AL88             0
#define LV_DRAW_SW_SUPPORT_A8               0
#define LV_DRAW_SW_SUPPORT_I1               0

#define LV_FONT_MONTSERRAT_14               1
#define LV_FONT_MONTSERRAT_16               0
#define LV_FONT_MONTSERRAT_20               0
#define LV_FONT_MONTSERRAT_22               0
#define LV_FONT_MONTSERRAT_24               1
#define LV_FONT_MONTSERRAT_48               0

#define LV_FONT_SOURCE_HAN_SANS_SC_14_CJK   1
#define LV_FONT_SOURCE_HAN_SANS_SC_16_CJK   0

#define LV_USE_ASSERT_NULL                  0
#define LV_USE_ASSERT_MALLOC                0
#define LV_USE_OBSERVER                     0
#define LV_WIDGETS_HAS_DEFAULT_VALUE        0

#define LV_USE_ANIMIMG                      0
#define LV_USE_ARC                          1
#define LV_USE_ARCLABEL                     0
#define LV_USE_BAR                          0
#define LV_USE_BUTTONMATRIX                 0
#define LV_USE_CALENDAR                     0
#define LV_USE_CANVAS                       0
#define LV_USE_CHART                        0
#define LV_USE_CHECKBOX                     0
#define LV_USE_DROPDOWN                     0
#define LV_USE_IMAGE                        0
#define LV_USE_IMAGEBUTTON                  0
#define LV_USE_KEYBOARD                     0
#define LV_USE_LED                          0
#define LV_USE_LINE                         0
#define LV_USE_LIST                         0
#define LV_USE_MENU                         0
#define LV_USE_MSGBOX                       0
#define LV_USE_ROLLER                       0
#define LV_USE_SCALE                        0
#define LV_USE_SLIDER                       0
#define LV_USE_SPAN                         0
#define LV_USE_SPINBOX                      0
#define LV_USE_SPINNER                      0
#define LV_USE_SWITCH                       0
#define LV_USE_TABLE                        0
#define LV_USE_TABVIEW                      0
#define LV_USE_TEXTAREA                     0
#define LV_USE_TILEVIEW                     0
#define LV_USE_WIN                          0

#define LV_LABEL_TEXT_SELECTION             0
#define LV_LABEL_LONG_TXT_HINT              0

#define LV_USE_THEME_DEFAULT                0
#define LV_USE_THEME_SIMPLE                 0
#define LV_USE_THEME_MONO                   0
#define LV_USE_FLEX                         0
#define LV_USE_GRID                         0

#define LV_USE_SDL                          0
#define LV_USE_FS_STDIO                     0
#define LV_USE_LODEPNG                      0
#define LV_USE_FREETYPE                     0
#define LV_USE_THORVG_INTERNAL              0
#define LV_USE_LOTTIE                       0
#define LV_USE_SYSMON                       0

#endif
