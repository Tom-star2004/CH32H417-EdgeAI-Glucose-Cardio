#ifndef LV_PORT_DISP_H
#define LV_PORT_DISP_H

#include "lvgl.h"

typedef struct {
    uint32_t flush_count;
    uint32_t frame_count;
    uint32_t pixel_count;
    uint32_t total_flush_ms;
    uint32_t max_flush_ms;
    uint32_t max_flush_pixels;
} lv_port_disp_stats_t;

void lv_port_disp_init(void);
lv_display_t * lv_port_disp_get_display(void);
uint32_t lv_port_disp_get_flush_count(void);
void lv_port_disp_get_stats(lv_port_disp_stats_t * stats);

#endif
