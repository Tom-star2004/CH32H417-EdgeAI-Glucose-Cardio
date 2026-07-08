#include "lv_port_disp.h"

#include <stdint.h>

#include "board_config.h"
#include "debug.h"
#include "ili9488.h"

#ifndef BOARD_LCD_LVGL_RGB888_DIRECT
#define BOARD_LCD_LVGL_RGB888_DIRECT  0U
#endif

#if BOARD_LCD_LVGL_RGB888_DIRECT
#define BYTE_PER_PIXEL          3U
#define LV_PORT_COLOR_FORMAT    LV_COLOR_FORMAT_RGB888
#else
#define BYTE_PER_PIXEL          2U
#define LV_PORT_COLOR_FORMAT    LV_COLOR_FORMAT_RGB565
#endif

#if BOARD_LCD_COLMOD == 0x55U
#define LCD_BUS_BYTE_PER_PIXEL  2U
#else
#define LCD_BUS_BYTE_PER_PIXEL  3U
#endif

#ifndef BOARD_LCD_PROFILE
#define BOARD_LCD_PROFILE   0U
#endif

#define LV_PORT_FLUSH_AREA_DIAG_ENABLED  1U
#define LV_PORT_FLUSH_AREA_DIAG_MS       1000U

#if BOARD_LCD_PROFILE
#define BOARD_LCD_PROFILE_WINDOW_MS  1000U
#endif

static lv_display_t * g_display = NULL;
static uint32_t g_flush_count = 0U;
static uint32_t g_frame_count = 0U;
static uint32_t g_pixel_count = 0U;
static uint32_t g_total_flush_ms = 0U;
static uint32_t g_max_flush_ms = 0U;
static uint32_t g_max_flush_pixels = 0U;
/* R5.0 异步路径：disp_flush 启动 DMA 后立即返回，最后一个 chunk DMA TC IRQ 内
 * 回调 disp_flush_async_complete → lv_display_flush_ready。LVGL 9 文档明确：
 * lv_display_flush_ready 可从任意线程/IRQ 调用。 */
#ifndef BOARD_LCD_DISP_ASYNC
#define BOARD_LCD_DISP_ASYNC  1U
#endif

#if BOARD_LCD_DISP_ASYNC
/* IRQ 上下文调用。仅做 LVGL flush_ready 通知，不做任何阻塞操作。 */
static void disp_flush_async_complete(void)
{
    if(g_display != NULL) {
        lv_display_flush_ready(g_display);
    }
}
#endif
#if LV_PORT_FLUSH_AREA_DIAG_ENABLED
static uint32_t g_area_diag_last_ms = 0U;
static uint32_t g_area_diag_flush_count = 0U;
static uint32_t g_area_diag_frame_count = 0U;
static uint32_t g_area_diag_pixel_count = 0U;
static uint32_t g_area_diag_max_ms = 0U;
static uint32_t g_area_diag_max_pixels = 0U;
static uint32_t g_area_diag_max_rows = 0U;
static uint32_t g_area_diag_full_width_count = 0U;
#endif

#if BOARD_LCD_PROFILE
static uint32_t g_profile_window_start_ms = 0U;
static uint32_t g_profile_window_count = 0U;
static uint32_t g_profile_window_bytes = 0U;
static uint32_t g_profile_window_total_ms = 0U;
static uint32_t g_profile_window_max_ms = 0U;
static uint32_t g_profile_window_max_pixels = 0U;
#endif

static void disp_flush(lv_display_t * disp, const lv_area_t * area, uint8_t * px_map)
{
    int32_t x1 = area->x1;
    int32_t y1 = area->y1;
    int32_t x2 = area->x2;
    int32_t y2 = area->y2;
    uint32_t width;
    uint32_t row_count;
    uint32_t pixel_count;
#if !BOARD_LCD_LVGL_RGB888_DIRECT
    const uint16_t * pixels;
#endif
    uint32_t profile_start_ms;
    uint32_t profile_elapsed_ms;
    uint32_t profile_now_ms;
#if LV_PORT_FLUSH_AREA_DIAG_ENABLED
    uint32_t area_diag_elapsed_ms;
    uint32_t area_diag_bus_bytes;
    uint32_t area_diag_kbs;
    uint32_t area_diag_mbps_x10;
    uint32_t area_diag_max_bus_bytes;
    uint32_t area_diag_max_mbps_x10;
#endif
#if BOARD_LCD_PROFILE
    uint32_t profile_window_elapsed;
#endif

    if(x2 < 0 || y2 < 0 || x1 >= (int32_t)BOARD_LCD_HOR_RES || y1 >= (int32_t)BOARD_LCD_VER_RES) {
        lv_display_flush_ready(disp);
        return;
    }

    if(x1 < 0) {
        x1 = 0;
    }
    if(y1 < 0) {
        y1 = 0;
    }
    if(x2 >= (int32_t)BOARD_LCD_HOR_RES) {
        x2 = (int32_t)BOARD_LCD_HOR_RES - 1;
    }
    if(y2 >= (int32_t)BOARD_LCD_VER_RES) {
        y2 = (int32_t)BOARD_LCD_VER_RES - 1;
    }

    width = (uint32_t)(x2 - x1 + 1);
    row_count = (uint32_t)(y2 - y1 + 1);
    pixel_count = width * row_count;
#if !BOARD_LCD_LVGL_RGB888_DIRECT
    pixels = (const uint16_t *)px_map;
#endif

    if(g_flush_count == 0U) {
        printf("disp_flush first area: (%ld,%ld)-(%ld,%ld), width=%lu, rows=%lu cf=%s\r\n",
               (long)x1, (long)y1, (long)x2, (long)y2,
               (unsigned long)width, (unsigned long)row_count,
#if BOARD_LCD_LVGL_RGB888_DIRECT
               "RGB888"
#else
               "RGB565"
#endif
               );
    }

    profile_start_ms = board_millis();

    ili9488_set_window((uint16_t)x1, (uint16_t)y1, (uint16_t)x2, (uint16_t)y2);
#if BOARD_LCD_LVGL_RGB888_DIRECT
    ili9488_write_rgb888(px_map, pixel_count);
#else
#if BOARD_LCD_DISP_ASYNC
    /* R5.0 异步路径：disp_flush_async_complete 在 DMA TC IRQ 内调 lv_display_flush_ready。
     * profile 统计含义变化——profile_elapsed_ms 现在仅记 disp_flush 调用-返回耗时
     * （≈ pack chunk 0 + DMA chunk 0 启动），而不再是整页完成时间。
     * 真正的整页时间看 ili9488 输出的 [LCD-FRAME] mode=ASYNC 日志。 */
    {
        uint8_t async_ok = ili9488_write_pixels_async(pixels, pixel_count, disp_flush_async_complete);
        if(async_ok == 0U) {
            /* 启动失败 fallback：同步推送 + 主线程末尾调 flush_ready。 */
            ili9488_write_pixels(pixels, pixel_count);
            disp_flush_async_complete();
        }
        /* async_ok != 0：cb 由 IRQ 触发，主线程末尾不再调 flush_ready。 */
    }
#else
    ili9488_write_pixels(pixels, pixel_count);
#endif
#endif

    profile_now_ms = board_millis();
    profile_elapsed_ms = (profile_now_ms >= profile_start_ms)
                            ? (profile_now_ms - profile_start_ms)
                            : 0U;
    g_pixel_count += pixel_count;
    g_total_flush_ms += profile_elapsed_ms;
    if(profile_elapsed_ms > g_max_flush_ms) {
        g_max_flush_ms = profile_elapsed_ms;
        g_max_flush_pixels = pixel_count;
    }
    if(lv_display_flush_is_last(disp)) {
        g_frame_count++;
    }

#if LV_PORT_FLUSH_AREA_DIAG_ENABLED
    if(g_area_diag_last_ms == 0U) {
        g_area_diag_last_ms = profile_now_ms;
    }
    g_area_diag_flush_count++;
    g_area_diag_pixel_count += pixel_count;
    if(lv_display_flush_is_last(disp)) {
        g_area_diag_frame_count++;
    }
    if(profile_elapsed_ms > g_area_diag_max_ms) {
        g_area_diag_max_ms = profile_elapsed_ms;
        g_area_diag_max_pixels = pixel_count;
        g_area_diag_max_rows = row_count;
    }
    if(width >= BOARD_LCD_HOR_RES) {
        g_area_diag_full_width_count++;
    }
    if((profile_now_ms < g_area_diag_last_ms) ||
       ((profile_now_ms - g_area_diag_last_ms) >= LV_PORT_FLUSH_AREA_DIAG_MS)) {
        area_diag_elapsed_ms = (profile_now_ms >= g_area_diag_last_ms)
                                  ? (profile_now_ms - g_area_diag_last_ms)
                                  : 0U;
        area_diag_bus_bytes = g_area_diag_pixel_count * LCD_BUS_BYTE_PER_PIXEL;
        area_diag_max_bus_bytes = g_area_diag_max_pixels * LCD_BUS_BYTE_PER_PIXEL;
        if(area_diag_elapsed_ms > 0U) {
            area_diag_kbs = area_diag_bus_bytes / area_diag_elapsed_ms;
            area_diag_mbps_x10 = (area_diag_bus_bytes * 80U) / (area_diag_elapsed_ms * 1000U);
        }
        else {
            area_diag_kbs = 0U;
            area_diag_mbps_x10 = 0U;
        }
        if(g_area_diag_max_ms > 0U) {
            area_diag_max_mbps_x10 = (area_diag_max_bus_bytes * 80U) / (g_area_diag_max_ms * 1000U);
        }
        else {
            area_diag_max_mbps_x10 = 0U;
        }
        printf("[FLUSH-AREA] flush=%lu frame=%lu px=%lu bus=%luKB/s %lu.%luMbps max=%lums/%lupx/%lurow maxbus=%lu.%luMbps fullw=%lu\r\n",
               (unsigned long)g_area_diag_flush_count,
               (unsigned long)g_area_diag_frame_count,
               (unsigned long)g_area_diag_pixel_count,
               (unsigned long)area_diag_kbs,
               (unsigned long)(area_diag_mbps_x10 / 10U),
               (unsigned long)(area_diag_mbps_x10 % 10U),
               (unsigned long)g_area_diag_max_ms,
               (unsigned long)g_area_diag_max_pixels,
               (unsigned long)g_area_diag_max_rows,
               (unsigned long)(area_diag_max_mbps_x10 / 10U),
               (unsigned long)(area_diag_max_mbps_x10 % 10U),
               (unsigned long)g_area_diag_full_width_count);
        g_area_diag_last_ms = profile_now_ms;
        g_area_diag_flush_count = 0U;
        g_area_diag_frame_count = 0U;
        g_area_diag_pixel_count = 0U;
        g_area_diag_max_ms = 0U;
        g_area_diag_max_pixels = 0U;
        g_area_diag_max_rows = 0U;
        g_area_diag_full_width_count = 0U;
    }
#endif

#if BOARD_LCD_PROFILE
    if(g_profile_window_count == 0U) {
        g_profile_window_start_ms = profile_now_ms;
    }
    g_profile_window_count++;
    g_profile_window_bytes += pixel_count * LCD_BUS_BYTE_PER_PIXEL;
    g_profile_window_total_ms += profile_elapsed_ms;
    if(profile_elapsed_ms > g_profile_window_max_ms) {
        g_profile_window_max_ms = profile_elapsed_ms;
        g_profile_window_max_pixels = pixel_count;
    }

    profile_window_elapsed = (profile_now_ms >= g_profile_window_start_ms)
                                ? (profile_now_ms - g_profile_window_start_ms)
                                : 0U;
    if(profile_window_elapsed >= BOARD_LCD_PROFILE_WINDOW_MS) {
        uint32_t avg_ms = (g_profile_window_count > 0U)
                             ? (g_profile_window_total_ms / g_profile_window_count)
                             : 0U;
        printf("[FLUSH] win=%lums n=%lu bytes=%lu maxms=%lu maxpx=%lu avgms=%lu\r\n",
               (unsigned long)profile_window_elapsed,
               (unsigned long)g_profile_window_count,
               (unsigned long)g_profile_window_bytes,
               (unsigned long)g_profile_window_max_ms,
               (unsigned long)g_profile_window_max_pixels,
               (unsigned long)avg_ms);
        g_profile_window_start_ms = profile_now_ms;
        g_profile_window_count = 0U;
        g_profile_window_bytes = 0U;
        g_profile_window_total_ms = 0U;
        g_profile_window_max_ms = 0U;
        g_profile_window_max_pixels = 0U;
    }
#endif

    g_flush_count++;
#if BOARD_LCD_LVGL_RGB888_DIRECT || !BOARD_LCD_DISP_ASYNC
    /* 非异步路径（同步推送 / RGB888 直发）：末尾调一次。
     * 异步路径下 lv_display_flush_ready 已由 disp_flush_async_complete 在 IRQ 或 fallback 内调过。 */
    lv_display_flush_ready(disp);
#else
    (void)disp;
#endif
}

void lv_port_disp_init(void)
{
    LV_ATTRIBUTE_MEM_ALIGN static uint8_t buf1[BOARD_LCD_HOR_RES * BOARD_LCD_DRAW_BUF_LINES * BYTE_PER_PIXEL]
        __attribute__((section(".lvgl_buf"), aligned(4)));

    ili9488_init();

    g_display = lv_display_create(BOARD_LCD_HOR_RES, BOARD_LCD_VER_RES);
    lv_display_set_default(g_display);
    lv_display_set_color_format(g_display, LV_PORT_COLOR_FORMAT);
    lv_display_set_flush_cb(g_display, disp_flush);
    lv_display_set_buffers(g_display, buf1, NULL, sizeof(buf1), LV_DISPLAY_RENDER_MODE_PARTIAL);

    printf("lv_port_disp_init: cf=%d, buf_lines=%u, buf_bytes=%u\r\n",
           (int)lv_display_get_color_format(g_display),
           (unsigned)BOARD_LCD_DRAW_BUF_LINES,
           (unsigned)sizeof(buf1));
}

lv_display_t * lv_port_disp_get_display(void)
{
    return g_display;
}

uint32_t lv_port_disp_get_flush_count(void)
{
    return g_flush_count;
}

void lv_port_disp_get_stats(lv_port_disp_stats_t * stats)
{
    if(stats == NULL) {
        return;
    }

    stats->flush_count = g_flush_count;
    stats->frame_count = g_frame_count;
    stats->pixel_count = g_pixel_count;
    stats->total_flush_ms = g_total_flush_ms;
    stats->max_flush_ms = g_max_flush_ms;
    stats->max_flush_pixels = g_max_flush_pixels;
}
