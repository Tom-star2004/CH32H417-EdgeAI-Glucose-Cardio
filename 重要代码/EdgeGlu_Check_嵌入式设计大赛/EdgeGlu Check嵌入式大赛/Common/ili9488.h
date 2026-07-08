#ifndef ILI9488_H
#define ILI9488_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t dma_chunks;
    uint32_t dma_bytes;
    uint32_t frame_count;
    uint32_t frame_bytes;
    uint32_t frame_pack_ms;
    uint32_t frame_dma_wait_ms;
    uint32_t frame_total_ms;
    uint32_t frame_chunks;
    uint8_t dma_ready;
} ili9488_stats_t;

void ili9488_init(void);
void ili9488_set_backlight(bool on);
void ili9488_display_on(void);
void ili9488_display_off(void);
void ili9488_recover_display(void);
void ili9488_guard_display_state(void);
void ili9488_fill_screen(uint16_t color);
void ili9488_set_window(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2);
void ili9488_write_pixels(const uint16_t * colors, uint32_t pixel_count);
void ili9488_write_pixels_rect(const uint16_t * colors,
                               uint32_t width,
                               uint32_t height,
                               uint32_t stride);
/* R5.0 异步路径：启动 chunk-level pipeline，立刻返回；最后一个 chunk DMA TC IRQ
 * 触发时调 on_complete。调用前需 ili9488_set_window() 设好窗口。
 * 调用约束：
 *   - 当前任意时刻仅允许一个异步推送在进行（LVGL flush 自互斥，OK）
 *   - on_complete 在 IRQ 上下文运行，需短小（典型场景内调 lv_display_flush_ready）
 *   - 返回值 0 = 启动失败（DMA 不可用 / 已忙），调用方应回退同步 write_pixels */
uint8_t ili9488_write_pixels_async(const uint16_t * colors,
                                   uint32_t pixel_count,
                                   void (*on_complete)(void));
/* 查询异步推送是否仍在进行；非 0 表示忙。 */
uint8_t ili9488_async_is_busy(void);
/* R4.0: 直发 LVGL 的 RGB888 (内存 [B,G,R]) 缓冲到 ILI9488。
 * 调用前应已 ili9488_set_window()。不做位移拆位，仅 memcpy 中转 + DMA。
 * pixel_count 为像素数（字节数 = pixel_count * 3）。 */
void ili9488_write_rgb888(const uint8_t * colors, uint32_t pixel_count);
void ili9488_get_stats(ili9488_stats_t * stats);

#endif
