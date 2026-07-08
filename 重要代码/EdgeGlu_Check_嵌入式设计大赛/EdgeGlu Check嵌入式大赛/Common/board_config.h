#ifndef BOARD_CONFIG_H
#define BOARD_CONFIG_H

#include <stdint.h>

#include "ch32h417.h"

#define BOARD_LCD_HOR_RES             480U
#define BOARD_LCD_VER_RES             320U
#define BOARD_LCD_DRAW_BUF_LINES      BOARD_LCD_VER_RES

#define BOARD_LCD_SPI                 SPI4
#define BOARD_LCD_SPI_TX_ONLY         1U
#define BOARD_LCD_SPI_HIGH_SPEED      1U
#define BOARD_LCD_SPI_HIGH_SPEED_MODE SPI_HIGH_SPEED_MODE2
/* R3.3: HB1 实测 100 MHz（FPRE=/4），Mode4 仅 3.125 MHz、Mode2 仅 12.5 MHz，
 * 都解释了"从上到下扫"的体感。提到 Mode1 (/4) 即 25 MHz，相比原始 8 倍提速。
 * 25 MHz 略超 ILI9488 datasheet 的 16.67 MHz 上限，实际多数模组可稳定。
 * 回退顺序：Mode1 (25MHz) -> Mode2 (12.5MHz) -> Mode3 (6.25MHz) -> Mode4 (3.125MHz)。 */
#define BOARD_LCD_SPI_PRESCALER       SPI_BaudRatePrescaler_Mode0
#define BOARD_LCD_SPI_RCC             RCC_HB1Periph_SPI4
/* R1: 启用 SPI4 TX DMA 同步路径以替代纯 CPU 轮询。颜色/方向异常时把此宏置 0 即可一键回退。 */
#define BOARD_LCD_USE_DMA             1U
/* R1: flush profile 采样开关。每秒输出一次 flush 计数/字节/最大耗时/平均耗时。
 * 关闭后 disp_flush 不引入额外计时分支，零开销。 */
#define BOARD_LCD_PROFILE             0U
#define BOARD_LCD_DMA_RCC             RCC_HBPeriph_DMA1
#define BOARD_LCD_DMA                 DMA1
#define BOARD_LCD_DMA_CHANNEL         DMA1_Channel1
#define BOARD_LCD_DMA_MUX_CHANNEL     DMA_MuxChannel1
#define BOARD_LCD_DMA_TX_REQUEST      69U
#define BOARD_LCD_DMA_TC_FLAG         DMA1_FLAG_TC1
#define BOARD_LCD_DMA_TE_FLAG         DMA1_FLAG_TE1
#define BOARD_LCD_DMA_CLEAR_FLAGS     (DMA1_FLAG_GL1 | DMA1_FLAG_TC1 | DMA1_FLAG_HT1 | DMA1_FLAG_TE1)
#define BOARD_LCD_DMA_BUF_BYTES       32760U
#define BOARD_LCD_DMA_MIN_BYTES       128U
#define BOARD_LCD_DMA_TIMEOUT_MS      100U

#define BOARD_LCD_GPIO_RCC            RCC_HB2Periph_GPIOE
/* R3.6 撤回：实测 0x55 屏幕完全不显示，回 0x66 稳定路径。
 * 16bit RGB565 在当前模组上需要额外配合（可能要先发 0x21 / 0x20 顺序、
 * 或屏 init 序列里 PIXFMT 与 0x3A 时序差异）。本工程不再追求 16bit。 */
#define BOARD_LCD_COLMOD              0x66U
#define BOARD_LCD_INVERT_COLORS       1U

/* R4.0 撤回：实测 RGB888 直发在 V5F 上更慢（pack 从 784ms 涨到 1172ms），
 * 且出现马赛克。真瓶颈不是 CPU 拆位，而是 V5F 跨核读 UI_RAM (0x20104000，
 * V3F 让出的 SRAM) 的带宽极低（约 0.4MB/s），多读 50% 数据时间也多 50%。
 * 暂置 0 回到稳定的 RGB565 路径；下一轮优化方向改为：
 *  - 把 ili9488 拆位热路径放进 .highcode + 单独 -O2
 *  - 把 LVGL buffer 缩到能装 DTCM 的大小（短缓冲多趟刷）
 * RGB888 直发的实现保留在 ili9488_write_rgb888()，便于将来 DMA 直读+硬件加速时复用。 */
#define BOARD_LCD_LVGL_RGB888_DIRECT  0U

#define BOARD_LCD_SCK_PORT            GPIOE
#define BOARD_LCD_SCK_PIN             GPIO_Pin_12
#define BOARD_LCD_SCK_SOURCE          GPIO_PinSource12
#define BOARD_LCD_SCK_AF              GPIO_AF5

#define BOARD_LCD_MISO_PORT           GPIOE
#define BOARD_LCD_MISO_PIN            GPIO_Pin_13
#define BOARD_LCD_MISO_SOURCE         GPIO_PinSource13
#define BOARD_LCD_MISO_AF             GPIO_AF5

#define BOARD_LCD_MOSI_PORT           GPIOE
#define BOARD_LCD_MOSI_PIN            GPIO_Pin_14
#define BOARD_LCD_MOSI_SOURCE         GPIO_PinSource14
#define BOARD_LCD_MOSI_AF             GPIO_AF5

#define BOARD_LCD_CS_PORT             GPIOE
#define BOARD_LCD_CS_PIN              GPIO_Pin_11

#define BOARD_LCD_RST_PORT            GPIOE
#define BOARD_LCD_RST_PIN             GPIO_Pin_10

#define BOARD_LCD_DC_PORT             GPIOE
#define BOARD_LCD_DC_PIN              GPIO_Pin_15

#define BOARD_LCD_BL_ALWAYS_ON        1U

#define BOARD_TOUCH_GPIO_RCC          RCC_HB2Periph_GPIOC

#define BOARD_TOUCH_SCL_PORT          GPIOC
#define BOARD_TOUCH_SCL_PIN           GPIO_Pin_0

#define BOARD_TOUCH_SDA_PORT          GPIOC
#define BOARD_TOUCH_SDA_PIN           GPIO_Pin_3

#define BOARD_TOUCH_INT_PORT          GPIOC
#define BOARD_TOUCH_INT_PIN           GPIO_Pin_10

#define BOARD_TOUCH_RST_PORT          GPIOC
#define BOARD_TOUCH_RST_PIN           GPIO_Pin_13

#define BOARD_TOUCH_I2C_DELAY_US      3U
#define BOARD_TOUCH_ADDR_7BIT         0x38U

/*
 * Touch mapping for the current LCD mounting.
 * If touch direction is wrong later, only adjust these three macros.
 */
#define BOARD_TOUCH_SWAP_XY           1U
#define BOARD_TOUCH_MIRROR_X          1U
#define BOARD_TOUCH_MIRROR_Y          1U

void board_lvgl_tick_init(void);
void board_lvgl_tick_handler(void);
uint32_t board_millis(void);

#endif
