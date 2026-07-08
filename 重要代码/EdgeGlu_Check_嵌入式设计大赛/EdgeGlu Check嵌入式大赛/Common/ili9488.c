#include "ili9488.h"

#include <string.h>

#include "board_config.h"
#include "debug.h"
#include "ch32h417_rcc.h"
#if BOARD_LCD_USE_DMA
#include "ch32h417_dma.h"
/* NVIC_EnableIRQ / NVIC_SetPriority / DMA1_Channel1_IRQn 由 ch32h417.h（间接含 core_riscv.h）提供。 */
#endif

#if BOARD_LCD_COLMOD == 0x55U
#define ILI9488_BUS_BYTES_PER_PIXEL  2U
#else
#define ILI9488_BUS_BYTES_PER_PIXEL  3U
#endif

/* hot path 标记：放进 ITCM (.highcode)，pack/DMA 循环跑得快一截 */
#define LCD_HOT __attribute__((section(".highcode")))

void ili9488_display_on(void);
void ili9488_display_off(void);
void ili9488_fill_screen(uint16_t color);
static void ili9488_apply_color_state(void);
static void ili9488_apply_display_state(void);
static void ili9488_write_color(uint16_t color);
#if BOARD_LCD_USE_DMA
static void ili9488_dma_init(void);
static LCD_HOT uint8_t ili9488_dma_start(const uint8_t * data, uint32_t len);
static LCD_HOT void ili9488_dma_wait_complete(void);
static void ili9488_write_bytes(const uint8_t * data, uint32_t len);
/* R5.0 异步路径：不前置 wait，仅配置 + 启动 DMA + enable TC IT。 */
static LCD_HOT uint8_t ili9488_dma_start_async(const uint8_t * data, uint32_t len);
static LCD_HOT void ili9488_async_start_next_chunk(void);
#endif
static LCD_HOT void ili9488_write_pixels_core(const uint16_t * colors,
                                              uint32_t width,
                                              uint32_t height,
                                              uint32_t stride);

#if BOARD_LCD_USE_DMA
static uint8_t g_lcd_dma_buf[2U][BOARD_LCD_DMA_BUF_BYTES] __attribute__((aligned(32)));
static uint8_t g_lcd_dma_ready = 0U;
static uint8_t g_lcd_dma_first_large_log = 0U;
static uint8_t g_lcd_dma_busy = 0U;
static const uint8_t * g_lcd_dma_active_data = NULL;
static uint32_t g_lcd_dma_active_len = 0U;
static uint32_t g_lcd_dma_start_ms = 0U;
static uint32_t g_lcd_dma_chunks = 0U;
static uint32_t g_lcd_dma_bytes = 0U;
static uint32_t g_lcd_dma_max_ms = 0U;
static uint32_t g_lcd_dma_max_len = 0U;
static uint32_t g_lcd_dma_max_wait_ms = 0U;
static uint32_t g_lcd_dma_wait_total_ms = 0U;
static uint32_t g_lcd_pack_max_ms = 0U;
static uint32_t g_lcd_pack_max_len = 0U;
static uint32_t g_lcd_frame_count = 0U;
static uint32_t g_lcd_frame_bytes = 0U;
static uint32_t g_lcd_frame_pack_ms = 0U;
static uint32_t g_lcd_frame_dma_wait_ms = 0U;
static uint32_t g_lcd_frame_total_ms = 0U;
static uint32_t g_lcd_frame_chunks = 0U;
static uint8_t g_lcd_frame_log_count = 0U;
static uint8_t g_lcd_dma_max_log_count = 0U;

/* R5.0 异步推送状态。LVGL flush 通过 ili9488_write_pixels_async() 启动，
 * IRQ 内驱动 chunk 状态机，最后一个 chunk DMA 完成时调 on_complete()
 * （典型场景：内部调 lv_display_flush_ready）。
 * 同一时刻仅允许一次异步推送，LVGL flush 串行调用自然满足。 */
static const uint16_t * g_async_src = NULL;
static uint32_t g_async_remaining_px = 0U;
static uint8_t g_async_buf_index = 0U;
static volatile uint8_t g_async_in_progress = 0U;
static void (*g_async_on_complete)(void) = NULL;
static uint32_t g_async_frame_start_ms = 0U;
static uint32_t g_async_frame_pack_ms = 0U;
static uint32_t g_async_frame_wait_start_ms = 0U;
static uint32_t g_async_frame_chunks_start = 0U;
static uint32_t g_async_frame_bytes = 0U;
static uint32_t g_lcd_async_irq_count = 0U;
#endif

static void lcd_cs_low(void)
{
    GPIO_ResetBits(BOARD_LCD_CS_PORT, BOARD_LCD_CS_PIN);
}

static void lcd_cs_high(void)
{
    GPIO_SetBits(BOARD_LCD_CS_PORT, BOARD_LCD_CS_PIN);
}

static void lcd_dc_command(void)
{
    GPIO_ResetBits(BOARD_LCD_DC_PORT, BOARD_LCD_DC_PIN);
}

static void lcd_dc_data(void)
{
    GPIO_SetBits(BOARD_LCD_DC_PORT, BOARD_LCD_DC_PIN);
}

static void lcd_reset_low(void)
{
    GPIO_ResetBits(BOARD_LCD_RST_PORT, BOARD_LCD_RST_PIN);
}

static void lcd_reset_high(void)
{
    GPIO_SetBits(BOARD_LCD_RST_PORT, BOARD_LCD_RST_PIN);
}

static void spi_wait_idle(void)
{
    while(SPI_I2S_GetFlagStatus(BOARD_LCD_SPI, SPI_I2S_FLAG_BSY) != RESET) {
    }
}

#if BOARD_LCD_USE_DMA
static LCD_HOT void spi_write8(uint8_t value)
{
    while(SPI_I2S_GetFlagStatus(BOARD_LCD_SPI, SPI_I2S_FLAG_TXE) == RESET) {
    }
    SPI_I2S_SendData(BOARD_LCD_SPI, value);
}
#else
static uint8_t spi_transfer8(uint8_t value)
{
    while(SPI_I2S_GetFlagStatus(BOARD_LCD_SPI, SPI_I2S_FLAG_TXE) == RESET) {
    }
    SPI_I2S_SendData(BOARD_LCD_SPI, value);
    while(SPI_I2S_GetFlagStatus(BOARD_LCD_SPI, SPI_I2S_FLAG_RXNE) == RESET) {
    }
    return (uint8_t)SPI_I2S_ReceiveData(BOARD_LCD_SPI);
}
#endif

#if BOARD_LCD_USE_DMA
static void ili9488_dma_init(void)
{
    RCC_HBPeriphClockCmd(BOARD_LCD_DMA_RCC, ENABLE);
    DMA_MuxChannelConfig(BOARD_LCD_DMA_MUX_CHANNEL, BOARD_LCD_DMA_TX_REQUEST);
    /* R5.0 enable TC + TE interrupt（同步路径不会触发，因 DMA_Cmd DISABLE 后 IRQ pending 已清）
     * IRQ handler 内通过 g_async_in_progress 区分是否处理。
     * CFGR_CLEAR_Mask 在 DMA_Init 中不清低 4 bit，因此一次 enable 即可。 */
    DMA_ITConfig(BOARD_LCD_DMA_CHANNEL, DMA_IT_TC | DMA_IT_TE, ENABLE);
    /* priority 0x60：低于 TIM3 1ms 心跳 (0x20)、TIM4 ECG (0x10)、TIM6 LVGL tick (0x01)；
     * 与 USART (0x40) 同级偏低。让关键时序敏感 IRQ 可抢占本 IRQ 内 pack 阶段（约 0.3ms/chunk）。 */
    NVIC_SetPriority(DMA1_Channel1_IRQn, 0x60);
    NVIC_EnableIRQ(DMA1_Channel1_IRQn);
    g_lcd_dma_ready = 1U;
    printf("[LCD] SPI4 DMA ready: req=%u buf=%u x2 colmod=0x%02X prescaler=0x%04X irq=on\r\n",
           (unsigned)BOARD_LCD_DMA_TX_REQUEST,
           (unsigned)BOARD_LCD_DMA_BUF_BYTES,
           (unsigned)BOARD_LCD_COLMOD,
           (unsigned)BOARD_LCD_SPI_PRESCALER);
}

static LCD_HOT void ili9488_write_bytes_polling(const uint8_t * data, uint32_t len)
{
    uint32_t i;

    for(i = 0U; i < len; i++) {
        spi_write8(data[i]);
    }
    spi_wait_idle();
}

static LCD_HOT uint8_t ili9488_dma_start(const uint8_t * data, uint32_t len)
{
    DMA_InitTypeDef dma_init = {0};

    if((data == NULL) || (len == 0U)) {
        return 0U;
    }

    ili9488_dma_wait_complete();
    if((g_lcd_dma_ready == 0U) || (len < BOARD_LCD_DMA_MIN_BYTES) || (len > 0xFFFFU)) {
        return 0U;
    }

    DMA_Cmd(BOARD_LCD_DMA_CHANNEL, DISABLE);
    DMA_ClearFlag(BOARD_LCD_DMA, BOARD_LCD_DMA_CLEAR_FLAGS);

    dma_init.DMA_PeripheralBaseAddr = (uint32_t)&BOARD_LCD_SPI->DATAR;
    dma_init.DMA_Memory0BaseAddr = (uint32_t)data;
    dma_init.DMA_DIR = DMA_DIR_PeripheralDST;
    dma_init.DMA_BufferSize = len;
    dma_init.DMA_PeripheralInc = DMA_PeripheralInc_Disable;
    dma_init.DMA_MemoryInc = DMA_MemoryInc_Enable;
    dma_init.DMA_PeripheralDataSize = DMA_PeripheralDataSize_Byte;
    dma_init.DMA_MemoryDataSize = DMA_MemoryDataSize_Byte;
    dma_init.DMA_Mode = DMA_Mode_Normal;
    dma_init.DMA_Priority = DMA_Priority_VeryHigh;
    dma_init.DMA_M2M = DMA_M2M_Disable;
    dma_init.DMA_BufferMode = DMA_SingleBufferMode;
    dma_init.DMA_Memory1BaseAddr = 0U;
    dma_init.DMA_DoubleBuffer_StartMemory = DMA_DoubleBufferMode_Memory_0;
    DMA_Init(BOARD_LCD_DMA_CHANNEL, &dma_init);

    SPI_I2S_DMACmd(BOARD_LCD_SPI, SPI_I2S_DMAReq_Tx, ENABLE);
    DMA_Cmd(BOARD_LCD_DMA_CHANNEL, ENABLE);
    g_lcd_dma_busy = 1U;
    g_lcd_dma_active_data = data;
    g_lcd_dma_active_len = len;
    g_lcd_dma_start_ms = board_millis();
    return 1U;
}

static LCD_HOT void ili9488_dma_wait_complete(void)
{
    uint16_t dma_left;
    uint8_t dma_ok = 1U;
    uint32_t len;
    uint32_t elapsed_ms;
    uint32_t wait_start_ms;
    uint32_t wait_block_ms;
    uint8_t wait_timeout = 0U;

    if(g_lcd_dma_busy == 0U) {
        return;
    }

    len = g_lcd_dma_active_len;
    wait_start_ms = board_millis();
    while(1) {
        if(DMA_GetFlagStatus(BOARD_LCD_DMA, BOARD_LCD_DMA_TE_FLAG) != RESET) {
            dma_ok = 0U;
            break;
        }
        if(DMA_GetCurrDataCounter(BOARD_LCD_DMA_CHANNEL) == 0U) {
            break;
        }
        if(DMA_GetFlagStatus(BOARD_LCD_DMA, BOARD_LCD_DMA_TC_FLAG) != RESET) {
            break;
        }
        if((board_millis() - g_lcd_dma_start_ms) > BOARD_LCD_DMA_TIMEOUT_MS) {
            wait_timeout = 1U;
            break;
        }
    }
    dma_left = DMA_GetCurrDataCounter(BOARD_LCD_DMA_CHANNEL);
    if(dma_left == 0U) {
        dma_ok = 1U;
    }
    else if(wait_timeout != 0U) {
        dma_ok = 0U;
    }

    DMA_Cmd(BOARD_LCD_DMA_CHANNEL, DISABLE);
    SPI_I2S_DMACmd(BOARD_LCD_SPI, SPI_I2S_DMAReq_Tx, DISABLE);
    spi_wait_idle();
    DMA_ClearFlag(BOARD_LCD_DMA, BOARD_LCD_DMA_CLEAR_FLAGS);
    g_lcd_dma_busy = 0U;
    elapsed_ms = board_millis() - g_lcd_dma_start_ms;
    wait_block_ms = board_millis() - wait_start_ms;
    g_lcd_dma_wait_total_ms += wait_block_ms;

    if(dma_ok == 0U) {
        g_lcd_dma_ready = 0U;
        printf("[LCD] DMA disabled: len=%lu left=%u, finish by polling\r\n",
               (unsigned long)len,
               (unsigned)dma_left);
        if(dma_left > 0U) {
            ili9488_write_bytes_polling(g_lcd_dma_active_data + (len - dma_left), dma_left);
        }
        g_lcd_dma_active_data = NULL;
        g_lcd_dma_active_len = 0U;
        return;
    }

    g_lcd_dma_chunks++;
    g_lcd_dma_bytes += len;
    if(wait_block_ms > g_lcd_dma_max_wait_ms) {
        g_lcd_dma_max_wait_ms = wait_block_ms;
    }
    if(elapsed_ms > g_lcd_dma_max_ms) {
        g_lcd_dma_max_ms = elapsed_ms;
        g_lcd_dma_max_len = len;
        if(g_lcd_dma_max_log_count < 8U) {
            g_lcd_dma_max_log_count++;
            printf("[LCD-DMA] max chunk len=%lu total=%lums wait=%lums speed=%luKB/s pack_max=%lums/%luB hs=0x%04X stat=0x%04X mux0_3=0x%08lX\r\n",
                   (unsigned long)g_lcd_dma_max_len,
                   (unsigned long)elapsed_ms,
                   (unsigned long)wait_block_ms,
                   (unsigned long)(elapsed_ms > 0U ? (len / elapsed_ms) : 0U),
                   (unsigned long)g_lcd_pack_max_ms,
                   (unsigned long)g_lcd_pack_max_len,
                   (unsigned)BOARD_LCD_SPI->HSCR,
                   (unsigned)BOARD_LCD_SPI->STATR,
                   (unsigned long)DMAMUX->CFGR0_3);
        }
    }
    if((g_lcd_dma_first_large_log == 0U) && (len >= 1024U)) {
        g_lcd_dma_first_large_log = 1U;
        printf("[LCD] DMA active: first large tx=%lu bytes\r\n", (unsigned long)len);
    }
    g_lcd_dma_active_data = NULL;
    g_lcd_dma_active_len = 0U;
}

static void ili9488_write_bytes(const uint8_t * data, uint32_t len)
{
    if(ili9488_dma_start(data, len) != 0U) {
        ili9488_dma_wait_complete();
        return;
    }

    ili9488_write_bytes_polling(data, len);
}

/* R5.0 异步 DMA start：与 ili9488_dma_start 唯一区别是不前置 wait_complete
 * （由 IRQ 内已 disable + 清状态完成 chunk 切换）。其余配置完全一致。 */
static LCD_HOT uint8_t ili9488_dma_start_async(const uint8_t * data, uint32_t len)
{
    DMA_InitTypeDef dma_init = {0};

    if((data == NULL) || (len == 0U)) {
        return 0U;
    }
    if((g_lcd_dma_ready == 0U) || (len < BOARD_LCD_DMA_MIN_BYTES) || (len > 0xFFFFU)) {
        return 0U;
    }

    /* IRQ 路径调用前 g_lcd_dma_busy 应已为 0（上一 chunk done 后 IRQ 清掉）。
     * 首个 chunk 由主线程同步调用，此时 busy 也为 0。保险起见再 disable。 */
    DMA_Cmd(BOARD_LCD_DMA_CHANNEL, DISABLE);
    DMA_ClearFlag(BOARD_LCD_DMA, BOARD_LCD_DMA_CLEAR_FLAGS);

    dma_init.DMA_PeripheralBaseAddr = (uint32_t)&BOARD_LCD_SPI->DATAR;
    dma_init.DMA_Memory0BaseAddr = (uint32_t)data;
    dma_init.DMA_DIR = DMA_DIR_PeripheralDST;
    dma_init.DMA_BufferSize = len;
    dma_init.DMA_PeripheralInc = DMA_PeripheralInc_Disable;
    dma_init.DMA_MemoryInc = DMA_MemoryInc_Enable;
    dma_init.DMA_PeripheralDataSize = DMA_PeripheralDataSize_Byte;
    dma_init.DMA_MemoryDataSize = DMA_MemoryDataSize_Byte;
    dma_init.DMA_Mode = DMA_Mode_Normal;
    dma_init.DMA_Priority = DMA_Priority_VeryHigh;
    dma_init.DMA_M2M = DMA_M2M_Disable;
    dma_init.DMA_BufferMode = DMA_SingleBufferMode;
    dma_init.DMA_Memory1BaseAddr = 0U;
    dma_init.DMA_DoubleBuffer_StartMemory = DMA_DoubleBufferMode_Memory_0;
    /* DMA_Init 用 CFGR_CLEAR_Mask=0xFFFE000F，保留低 4 bit 的 TC/HT/TE IT enable。
     * 故每次 chunk 配置无需重新调 DMA_ITConfig。 */
    DMA_Init(BOARD_LCD_DMA_CHANNEL, &dma_init);

    SPI_I2S_DMACmd(BOARD_LCD_SPI, SPI_I2S_DMAReq_Tx, ENABLE);
    DMA_Cmd(BOARD_LCD_DMA_CHANNEL, ENABLE);
    g_lcd_dma_busy = 1U;
    g_lcd_dma_active_data = data;
    g_lcd_dma_active_len = len;
    g_lcd_dma_start_ms = board_millis();
    return 1U;
}

/* R5.0 异步状态机：pack 下一个 chunk 到 ping-pong buf 并启动 DMA。
 * 主线程首次调用 + IRQ 内 chunk-done 时调用。
 * remaining_px == 0 时表示整页完成，调 on_complete cb（典型即 lv_display_flush_ready）。
 * 注意：本函数在 IRQ 上下文也会跑，pack 0.3ms 量级，期间允许 TIM3 等高优先级 IRQ 抢占。 */
static LCD_HOT void ili9488_async_start_next_chunk(void)
{
    uint8_t * dma_buf;
    uint32_t dma_len = 0U;
    uint32_t pack_start_ms;
    uint32_t pack_elapsed_ms;
    uint32_t frame_total_ms;

    if(g_async_remaining_px == 0U) {
        /* 整页推送完成。spi_wait_idle 此刻 SPI BSY 已在最后一个 chunk done IRQ 内清过，
         * 此处只是保险。cs_high 收尾。 */
        spi_wait_idle();
        lcd_cs_high();
        frame_total_ms = board_millis() - g_async_frame_start_ms;
        g_lcd_frame_count++;
        g_lcd_frame_bytes = g_async_frame_bytes;
        g_lcd_frame_pack_ms = g_async_frame_pack_ms;
        g_lcd_frame_dma_wait_ms = g_lcd_dma_wait_total_ms - g_async_frame_wait_start_ms;
        g_lcd_frame_total_ms = frame_total_ms;
        g_lcd_frame_chunks = g_lcd_dma_chunks - g_async_frame_chunks_start;

        if((g_lcd_frame_log_count < 6U) ||
           (frame_total_ms >= 20U)) {
            if(g_lcd_frame_log_count < 250U) {
                g_lcd_frame_log_count++;
            }
            printf("[LCD-FRAME] px=%lu bytes=%lu chunks=%lu total=%lums pack=%lums wait=%lums rate=%luKB/s colmod=0x%02X mode=ASYNC irq=%lu\r\n",
                   (unsigned long)(g_async_frame_bytes / ILI9488_BUS_BYTES_PER_PIXEL),
                   (unsigned long)g_async_frame_bytes,
                   (unsigned long)g_lcd_frame_chunks,
                   (unsigned long)g_lcd_frame_total_ms,
                   (unsigned long)g_lcd_frame_pack_ms,
                   (unsigned long)g_lcd_frame_dma_wait_ms,
                   (unsigned long)(frame_total_ms > 0U ? (g_async_frame_bytes / frame_total_ms) : 0U),
                   (unsigned)BOARD_LCD_COLMOD,
                   (unsigned long)g_lcd_async_irq_count);
        }

        g_async_in_progress = 0U;
        if(g_async_on_complete != NULL) {
            void (*cb)(void) = g_async_on_complete;
            g_async_on_complete = NULL;
            cb();
        }
        return;
    }

    dma_buf = g_lcd_dma_buf[g_async_buf_index];
    pack_start_ms = board_millis();
#if BOARD_LCD_COLMOD == 0x55U
    while((g_async_remaining_px > 0U) && ((dma_len + 2U) <= BOARD_LCD_DMA_BUF_BYTES)) {
        dma_buf[dma_len++] = (uint8_t)(*g_async_src >> 8);
        dma_buf[dma_len++] = (uint8_t)(*g_async_src & 0xFFU);
        g_async_src++;
        g_async_remaining_px--;
    }
#else
    while((g_async_remaining_px > 0U) && ((dma_len + 3U) <= BOARD_LCD_DMA_BUF_BYTES)) {
        dma_buf[dma_len++] = (uint8_t)((*g_async_src >> 8) & 0xF8U);
        dma_buf[dma_len++] = (uint8_t)((*g_async_src >> 3) & 0xFCU);
        dma_buf[dma_len++] = (uint8_t)(*g_async_src << 3);
        g_async_src++;
        g_async_remaining_px--;
    }
#endif
    pack_elapsed_ms = board_millis() - pack_start_ms;
    if(pack_elapsed_ms > g_lcd_pack_max_ms) {
        g_lcd_pack_max_ms = pack_elapsed_ms;
        g_lcd_pack_max_len = dma_len;
    }
    g_async_frame_pack_ms += pack_elapsed_ms;

    if(ili9488_dma_start_async(dma_buf, dma_len) == 0U) {
        /* DMA 启动失败 fallback：同步推送当前 chunk，递归推进下一个。
         * 罕见路径（仅在 dma_ready=0 / 长度异常时进入）。 */
        ili9488_write_bytes_polling(dma_buf, dma_len);
        g_async_buf_index ^= 1U;
        ili9488_async_start_next_chunk();
        return;
    }
    g_async_buf_index ^= 1U;
}

/* R5.0 DMA1 Channel1 中断：异步路径下处理 chunk 切换，触发下一 chunk pack/start；
 * 最后一个 chunk done 时由 ili9488_async_start_next_chunk 调用户 callback。
 * 同步路径下 IRQ 也会进入（DMA TC IT 一直 enabled），仅清 flag 返回，避免反复触发；
 * 同步 wait_complete 仍能通过 CNTR == 0 正常退出。 */
void DMA1_Channel1_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));

LCD_HOT void DMA1_Channel1_IRQHandler(void)
{
    uint32_t len;
    uint32_t elapsed_ms;

    /* TE 优先：异常路径，标记 DMA 损坏，终止异步流程。 */
    if(DMA_GetITStatus(BOARD_LCD_DMA, DMA1_IT_TE1) != RESET) {
        DMA_ClearITPendingBit(BOARD_LCD_DMA, DMA1_IT_TE1);
        if(g_async_in_progress != 0U) {
            DMA_Cmd(BOARD_LCD_DMA_CHANNEL, DISABLE);
            SPI_I2S_DMACmd(BOARD_LCD_SPI, SPI_I2S_DMAReq_Tx, DISABLE);
            g_lcd_dma_busy = 0U;
            g_lcd_dma_ready = 0U;
            lcd_cs_high();
            g_async_in_progress = 0U;
            if(g_async_on_complete != NULL) {
                void (*cb)(void) = g_async_on_complete;
                g_async_on_complete = NULL;
                cb();
            }
        }
        return;
    }

    if(DMA_GetITStatus(BOARD_LCD_DMA, DMA1_IT_TC1) == RESET) {
        return;
    }
    DMA_ClearITPendingBit(BOARD_LCD_DMA, DMA1_IT_TC1);

    if(g_async_in_progress == 0U) {
        /* 同步路径：让主线程的 polling wait_complete 接管，IRQ 仅消化 pending flag。 */
        return;
    }

    g_lcd_async_irq_count++;
    len = g_lcd_dma_active_len;
    DMA_Cmd(BOARD_LCD_DMA_CHANNEL, DISABLE);
    SPI_I2S_DMACmd(BOARD_LCD_SPI, SPI_I2S_DMAReq_Tx, DISABLE);
    spi_wait_idle();   /* SPI BSY 在 TC 之后还有 1~2 byte 输出，<2us 完成。 */
    DMA_ClearFlag(BOARD_LCD_DMA, BOARD_LCD_DMA_CLEAR_FLAGS);
    g_lcd_dma_busy = 0U;
    elapsed_ms = board_millis() - g_lcd_dma_start_ms;
    g_lcd_dma_chunks++;
    g_lcd_dma_bytes += len;
    g_lcd_dma_wait_total_ms += elapsed_ms;   /* 异步路径下此值即各 chunk DMA 物理时长。 */
    if(elapsed_ms > g_lcd_dma_max_ms) {
        g_lcd_dma_max_ms = elapsed_ms;
        g_lcd_dma_max_len = len;
    }
    g_lcd_dma_active_data = NULL;
    g_lcd_dma_active_len = 0U;

    ili9488_async_start_next_chunk();
}
#endif

static void ili9488_write_color(uint16_t color)
{
#if BOARD_LCD_COLMOD == 0x55U
#if BOARD_LCD_USE_DMA
    spi_write8((uint8_t)(color >> 8));
    spi_write8((uint8_t)(color & 0xFFU));
#else
    (void)spi_transfer8((uint8_t)(color >> 8));
    (void)spi_transfer8((uint8_t)(color & 0xFFU));
#endif
#else
#if BOARD_LCD_USE_DMA
    spi_write8((uint8_t)((color >> 8) & 0xF8U));
    spi_write8((uint8_t)((color >> 3) & 0xFCU));
    spi_write8((uint8_t)(color << 3));
#else
    (void)spi_transfer8((uint8_t)((color >> 8) & 0xF8U));
    (void)spi_transfer8((uint8_t)((color >> 3) & 0xFCU));
    (void)spi_transfer8((uint8_t)(color << 3));
#endif
#endif
}

static LCD_HOT void ili9488_write_command(uint8_t command)
{
    lcd_cs_low();
    lcd_dc_command();
#if BOARD_LCD_USE_DMA
    spi_write8(command);
#else
    (void)spi_transfer8(command);
#endif
    spi_wait_idle();
    lcd_cs_high();
}

static LCD_HOT void ili9488_write_data_buf(const uint8_t * data, uint32_t len)
{
#if !BOARD_LCD_USE_DMA
    uint32_t i;
#endif

    lcd_cs_low();
    lcd_dc_data();
#if BOARD_LCD_USE_DMA
    ili9488_write_bytes(data, len);
#else
    for(i = 0U; i < len; i++) {
        (void)spi_transfer8(data[i]);
    }
    spi_wait_idle();
#endif
    lcd_cs_high();
}

static void ili9488_gpio_init(void)
{
    GPIO_InitTypeDef gpio_init = {0};
    SPI_InitTypeDef spi_init = {0};

    RCC_HB2PeriphClockCmd(RCC_HB2Periph_AFIO | BOARD_LCD_GPIO_RCC, ENABLE);
    RCC_HB1PeriphClockCmd(BOARD_LCD_SPI_RCC, ENABLE);

    GPIO_PinAFConfig(BOARD_LCD_SCK_PORT, BOARD_LCD_SCK_SOURCE, BOARD_LCD_SCK_AF);
    GPIO_PinAFConfig(BOARD_LCD_MOSI_PORT, BOARD_LCD_MOSI_SOURCE, BOARD_LCD_MOSI_AF);
    GPIO_PinAFConfig(BOARD_LCD_MISO_PORT, BOARD_LCD_MISO_SOURCE, BOARD_LCD_MISO_AF);

    gpio_init.GPIO_Pin = BOARD_LCD_SCK_PIN | BOARD_LCD_MOSI_PIN;
    gpio_init.GPIO_Speed = GPIO_Speed_Very_High;
    gpio_init.GPIO_Mode = GPIO_Mode_AF_PP;
    GPIO_Init(BOARD_LCD_SCK_PORT, &gpio_init);

    gpio_init.GPIO_Pin = BOARD_LCD_MISO_PIN;
    gpio_init.GPIO_Mode = GPIO_Mode_IN_FLOATING;
    GPIO_Init(BOARD_LCD_MISO_PORT, &gpio_init);

    gpio_init.GPIO_Pin = BOARD_LCD_CS_PIN | BOARD_LCD_RST_PIN | BOARD_LCD_DC_PIN;
    gpio_init.GPIO_Mode = GPIO_Mode_Out_PP;
    gpio_init.GPIO_Speed = GPIO_Speed_Very_High;
    GPIO_Init(BOARD_LCD_CS_PORT, &gpio_init);

    lcd_cs_high();
    lcd_reset_high();

#if BOARD_LCD_SPI_TX_ONLY
    spi_init.SPI_Direction = SPI_Direction_1Line_Tx;
#else
    spi_init.SPI_Direction = SPI_Direction_2Lines_FullDuplex;
#endif
    spi_init.SPI_Mode = SPI_Mode_Master;
    spi_init.SPI_DataSize = SPI_DataSize_8b;
    spi_init.SPI_CPOL = SPI_CPOL_Low;
    spi_init.SPI_CPHA = SPI_CPHA_1Edge;
    spi_init.SPI_NSS = SPI_NSS_Soft;
    spi_init.SPI_BaudRatePrescaler = BOARD_LCD_SPI_PRESCALER;
    spi_init.SPI_FirstBit = SPI_FirstBit_MSB;
    spi_init.SPI_CRCPolynomial = 7;
    SPI_Init(BOARD_LCD_SPI, &spi_init);
#if BOARD_LCD_SPI_HIGH_SPEED
    SPI_HighSpeedMode_Config(BOARD_LCD_SPI, BOARD_LCD_SPI_HIGH_SPEED_MODE, ENABLE);
#endif
    SPI_Cmd(BOARD_LCD_SPI, ENABLE);
#if BOARD_LCD_USE_DMA
    ili9488_dma_init();
#endif
}

static void ili9488_reset(void)
{
    lcd_reset_low();
    Delay_Ms(150);
    lcd_reset_high();
    Delay_Ms(120);
}

static void ili9488_apply_color_state(void)
{
    static const uint8_t cmd_36[] = {0xA8};
    static const uint8_t cmd_3a[] = {BOARD_LCD_COLMOD};

#if BOARD_LCD_INVERT_COLORS
    ili9488_write_command(0x21);
#else
    ili9488_write_command(0x20);
#endif
    ili9488_write_command(0x36);
    ili9488_write_data_buf(cmd_36, sizeof(cmd_36));
    ili9488_write_command(0x3A);
    ili9488_write_data_buf(cmd_3a, sizeof(cmd_3a));
}

static void ili9488_apply_display_state(void)
{
    ili9488_apply_color_state();
    ili9488_write_command(0x29);
}

void ili9488_init(void)
{
    RCC_ClocksTypeDef clocks = {0};
    static const uint8_t cmd_f7[] = {0xA9, 0x51, 0x2C, 0x82};
    static const uint8_t cmd_c0[] = {0x11, 0x09};
    static const uint8_t cmd_c1[] = {0x41};
    static const uint8_t cmd_c5[] = {0x00, 0x0A, 0x80};
    static const uint8_t cmd_b1[] = {0xB0, 0x11};
    static const uint8_t cmd_b4[] = {0x02};
    static const uint8_t cmd_b6[] = {0x02, 0x42};
    static const uint8_t cmd_b7[] = {0xC6};
    static const uint8_t cmd_be[] = {0x00, 0x04};
    static const uint8_t cmd_e9[] = {0x00};
    /* Landscape 480x320: keep current horizontal layout. */
    static const uint8_t cmd_36[] = {0xA8};
    static const uint8_t cmd_3a[] = {BOARD_LCD_COLMOD};
    static const uint8_t cmd_e0[] = {
        0x00, 0x07, 0x10, 0x09, 0x17, 0x0B, 0x41, 0x89,
        0x4B, 0x0A, 0x0C, 0x0E, 0x18, 0x1B, 0x0F
    };
    static const uint8_t cmd_e1[] = {
        0x00, 0x17, 0x1A, 0x04, 0x0E, 0x06, 0x2F, 0x45,
        0x43, 0x02, 0x0A, 0x09, 0x32, 0x36, 0x0F
    };

    ili9488_gpio_init();
    Delay_Ms(20);
    ili9488_reset();
    Delay_Ms(20);

    ili9488_write_command(0xF7);
    ili9488_write_data_buf(cmd_f7, sizeof(cmd_f7));

    ili9488_write_command(0xC0);
    ili9488_write_data_buf(cmd_c0, sizeof(cmd_c0));

    ili9488_write_command(0xC1);
    ili9488_write_data_buf(cmd_c1, sizeof(cmd_c1));

    ili9488_write_command(0xC5);
    ili9488_write_data_buf(cmd_c5, sizeof(cmd_c5));

    ili9488_write_command(0xB1);
    ili9488_write_data_buf(cmd_b1, sizeof(cmd_b1));

    ili9488_write_command(0xB4);
    ili9488_write_data_buf(cmd_b4, sizeof(cmd_b4));

    ili9488_write_command(0xB6);
    ili9488_write_data_buf(cmd_b6, sizeof(cmd_b6));

    ili9488_write_command(0xB7);
    ili9488_write_data_buf(cmd_b7, sizeof(cmd_b7));

    ili9488_write_command(0xBE);
    ili9488_write_data_buf(cmd_be, sizeof(cmd_be));

    ili9488_write_command(0xE9);
    ili9488_write_data_buf(cmd_e9, sizeof(cmd_e9));

    ili9488_write_command(0x36);
    ili9488_write_data_buf(cmd_36, sizeof(cmd_36));
    Delay_Ms(2);

    ili9488_write_command(0x3A);
    ili9488_write_data_buf(cmd_3a, sizeof(cmd_3a));
    Delay_Ms(2);

    ili9488_write_command(0xE0);
    ili9488_write_data_buf(cmd_e0, sizeof(cmd_e0));

    ili9488_write_command(0xE1);
    ili9488_write_data_buf(cmd_e1, sizeof(cmd_e1));

    ili9488_write_command(0x11);
    Delay_Ms(120);
    ili9488_apply_display_state();
    Delay_Ms(20);

    ili9488_set_backlight(true);

    /* R3.4: 一次性诊断打印，定位 SPI 实际速度。
     * 关心 4 件事：
     *  - BOARD_LCD_USE_DMA 编译时宏值（应为 1，0 表示宏没生效）
     *  - BOARD_LCD_SPI_PRESCALER 编译时宏值（Mode1=0x0008, BR=001, /4）
     *  - SPI4->CTLR1 运行时寄存器值（prescaler 真正写进硬件后的样子）
     *  - BR 字段抠出来 + 对应分频系数
     * 如果编译时 USE_DMA=0 -> 在 board_config.h 改了 1U 但 MRS 没增量重编 ili9488.c。
     * 如果 BR != 1 -> prescaler 宏没传到 SPI_Init 或被别处覆盖。 */
    RCC_GetClocksFreq(&clocks);
    printf("[LCD] init USE_DMA=%d tx_only=%u hs_en=%u hs_mode=0x%02X pres_macro=0x%04X CTLR1=0x%04X CTLR2=0x%04X STATR=0x%04X HSCR=0x%04X BR=%u div=/%u sys=%lu hclk=%lu core=%lu\r\n",
           (int)BOARD_LCD_USE_DMA,
           (unsigned)BOARD_LCD_SPI_TX_ONLY,
           (unsigned)BOARD_LCD_SPI_HIGH_SPEED,
           (unsigned)BOARD_LCD_SPI_HIGH_SPEED_MODE,
           (unsigned)BOARD_LCD_SPI_PRESCALER,
           (unsigned)BOARD_LCD_SPI->CTLR1,
           (unsigned)BOARD_LCD_SPI->CTLR2,
           (unsigned)BOARD_LCD_SPI->STATR,
           (unsigned)BOARD_LCD_SPI->HSCR,
           (unsigned)((BOARD_LCD_SPI->CTLR1 >> 3) & 7U),
           (unsigned)(1U << (((BOARD_LCD_SPI->CTLR1 >> 3) & 7U) + 1U)),
           (unsigned long)clocks.SYSCLK_Frequency,
           (unsigned long)clocks.HCLK_Frequency,
           (unsigned long)clocks.Core_Frequency);
}

void ili9488_set_backlight(bool on)
{
    (void)on;
}

void ili9488_display_on(void)
{
    ili9488_apply_display_state();
}

void ili9488_display_off(void)
{
    ili9488_write_command(0x28);
}

void ili9488_recover_display(void)
{
    ili9488_write_command(0x11);
    Delay_Ms(5);
    ili9488_apply_display_state();
    ili9488_set_backlight(true);
}

void ili9488_guard_display_state(void)
{
    ili9488_apply_color_state();
}

LCD_HOT void ili9488_set_window(uint16_t x1, uint16_t y1, uint16_t x2, uint16_t y2)
{
    uint8_t data[4];

    data[0] = (uint8_t)(x1 >> 8);
    data[1] = (uint8_t)(x1 & 0xFFU);
    data[2] = (uint8_t)(x2 >> 8);
    data[3] = (uint8_t)(x2 & 0xFFU);
    ili9488_write_command(0x2A);
    ili9488_write_data_buf(data, sizeof(data));

    data[0] = (uint8_t)(y1 >> 8);
    data[1] = (uint8_t)(y1 & 0xFFU);
    data[2] = (uint8_t)(y2 >> 8);
    data[3] = (uint8_t)(y2 & 0xFFU);
    ili9488_write_command(0x2B);
    ili9488_write_data_buf(data, sizeof(data));

    ili9488_write_command(0x2C);
}

void ili9488_fill_screen(uint16_t color)
{
    uint32_t pixel_count;
    uint32_t i;

    pixel_count = BOARD_LCD_HOR_RES * BOARD_LCD_VER_RES;
    ili9488_set_window(0U, 0U, (uint16_t)(BOARD_LCD_HOR_RES - 1U), (uint16_t)(BOARD_LCD_VER_RES - 1U));

    lcd_cs_low();
    lcd_dc_data();
    for(i = 0U; i < pixel_count; i++) {
        ili9488_write_color(color);
    }
    spi_wait_idle();
    lcd_cs_high();
}

void ili9488_write_pixels(const uint16_t * colors, uint32_t pixel_count)
{
    ili9488_write_pixels_core(colors, pixel_count, 1U, pixel_count);
}

void ili9488_write_pixels_rect(const uint16_t * colors,
                               uint32_t width,
                               uint32_t height,
                               uint32_t stride)
{
    ili9488_write_pixels_core(colors, width, height, stride);
}

uint8_t ili9488_async_is_busy(void)
{
#if BOARD_LCD_USE_DMA
    return g_async_in_progress;
#else
    return 0U;
#endif
}

uint8_t ili9488_write_pixels_async(const uint16_t * colors,
                                   uint32_t pixel_count,
                                   void (*on_complete)(void))
{
#if BOARD_LCD_USE_DMA
    if((colors == NULL) || (pixel_count == 0U)) {
        return 0U;
    }
    if(g_lcd_dma_ready == 0U) {
        return 0U;
    }
    if(g_async_in_progress != 0U) {
        /* LVGL flush 串行调用，理论上不会进入此分支；调用方应在外层避免。 */
        return 0U;
    }

    g_async_src = colors;
    g_async_remaining_px = pixel_count;
    g_async_buf_index = 0U;
    g_async_on_complete = on_complete;
    g_async_frame_start_ms = board_millis();
    g_async_frame_wait_start_ms = g_lcd_dma_wait_total_ms;
    g_async_frame_chunks_start = g_lcd_dma_chunks;
    g_async_frame_pack_ms = 0U;
    g_async_frame_bytes = pixel_count * ILI9488_BUS_BYTES_PER_PIXEL;
    g_async_in_progress = 1U;

    lcd_cs_low();
    lcd_dc_data();

    /* 主线程同步启动第一个 chunk；其后由 DMA TC IRQ 接管。 */
    ili9488_async_start_next_chunk();

    return 1U;
#else
    (void)colors;
    (void)pixel_count;
    (void)on_complete;
    return 0U;
#endif
}

void ili9488_get_stats(ili9488_stats_t * stats)
{
    if(stats == NULL) {
        return;
    }

#if BOARD_LCD_USE_DMA
    stats->dma_chunks = g_lcd_dma_chunks;
    stats->dma_bytes = g_lcd_dma_bytes;
    stats->frame_count = g_lcd_frame_count;
    stats->frame_bytes = g_lcd_frame_bytes;
    stats->frame_pack_ms = g_lcd_frame_pack_ms;
    stats->frame_dma_wait_ms = g_lcd_frame_dma_wait_ms;
    stats->frame_total_ms = g_lcd_frame_total_ms;
    stats->frame_chunks = g_lcd_frame_chunks;
    stats->dma_ready = g_lcd_dma_ready;
#else
    stats->dma_chunks = 0U;
    stats->dma_bytes = 0U;
    stats->frame_count = 0U;
    stats->frame_bytes = 0U;
    stats->frame_pack_ms = 0U;
    stats->frame_dma_wait_ms = 0U;
    stats->frame_total_ms = 0U;
    stats->frame_chunks = 0U;
    stats->dma_ready = 0U;
#endif
}

static LCD_HOT void ili9488_write_pixels_core(const uint16_t * colors,
                                              uint32_t width,
                                              uint32_t height,
                                              uint32_t stride)
{
    uint32_t row;
    const uint16_t * row_pixels;
    const uint16_t * pixel;
    const uint16_t * pixel_end;
#if BOARD_LCD_USE_DMA
    uint32_t dma_len;
    uint32_t frame_start_ms;
    uint32_t frame_total_ms;
    uint32_t frame_pack_ms = 0U;
    uint32_t frame_wait_start_ms;
    uint32_t frame_chunks_start;
    uint32_t frame_bytes;
    uint8_t dma_buf_index = 0U;
#endif

    if((colors == NULL) || (width == 0U) || (height == 0U) || (stride < width)) {
        return;
    }

#if BOARD_LCD_USE_DMA
    frame_start_ms = board_millis();
    frame_wait_start_ms = g_lcd_dma_wait_total_ms;
    frame_chunks_start = g_lcd_dma_chunks;
    frame_bytes = width * height * ILI9488_BUS_BYTES_PER_PIXEL;
#endif

    lcd_cs_low();
    lcd_dc_data();

    if(width == stride) {
        pixel = colors;
        pixel_end = colors + (width * height);
#if BOARD_LCD_USE_DMA
        while(pixel < pixel_end) {
            uint8_t * dma_buf = g_lcd_dma_buf[dma_buf_index];
            uint32_t pack_start_ms = board_millis();
            uint32_t pack_elapsed_ms;
            dma_len = 0U;
#if BOARD_LCD_COLMOD == 0x55U
            /* 16bit 每像素 2 字节，buf 利用率最大化（4092 像素/chunk vs 18bit 的 2728） */
            while((pixel < pixel_end) && ((dma_len + 2U) <= BOARD_LCD_DMA_BUF_BYTES)) {
                dma_buf[dma_len++] = (uint8_t)(*pixel >> 8);
                dma_buf[dma_len++] = (uint8_t)(*pixel & 0xFFU);
                pixel++;
            }
#else
            while((pixel < pixel_end) && ((dma_len + 3U) <= BOARD_LCD_DMA_BUF_BYTES)) {
                dma_buf[dma_len++] = (uint8_t)((*pixel >> 8) & 0xF8U);
                dma_buf[dma_len++] = (uint8_t)((*pixel >> 3) & 0xFCU);
                dma_buf[dma_len++] = (uint8_t)(*pixel << 3);
                pixel++;
            }
#endif
            pack_elapsed_ms = board_millis() - pack_start_ms;
            if(pack_elapsed_ms > g_lcd_pack_max_ms) {
                g_lcd_pack_max_ms = pack_elapsed_ms;
                g_lcd_pack_max_len = dma_len;
            }
            frame_pack_ms += pack_elapsed_ms;
            if(ili9488_dma_start(dma_buf, dma_len) == 0U) {
                ili9488_write_bytes_polling(dma_buf, dma_len);
            }
            dma_buf_index ^= 1U;
        }
        ili9488_dma_wait_complete();
#else
        while(pixel < pixel_end) {
            ili9488_write_color(*pixel);
            pixel++;
        }
#endif
    }
    else {
        for(row = 0U; row < height; row++) {
            row_pixels = colors + (row * stride);
            pixel = row_pixels;
            pixel_end = row_pixels + width;
#if BOARD_LCD_USE_DMA
            while(pixel < pixel_end) {
                uint8_t * dma_buf = g_lcd_dma_buf[dma_buf_index];
                uint32_t pack_start_ms = board_millis();
                uint32_t pack_elapsed_ms;
                dma_len = 0U;
#if BOARD_LCD_COLMOD == 0x55U
                while((pixel < pixel_end) && ((dma_len + 2U) <= BOARD_LCD_DMA_BUF_BYTES)) {
                    dma_buf[dma_len++] = (uint8_t)(*pixel >> 8);
                    dma_buf[dma_len++] = (uint8_t)(*pixel & 0xFFU);
                    pixel++;
                }
#else
                while((pixel < pixel_end) && ((dma_len + 3U) <= BOARD_LCD_DMA_BUF_BYTES)) {
                    dma_buf[dma_len++] = (uint8_t)((*pixel >> 8) & 0xF8U);
                    dma_buf[dma_len++] = (uint8_t)((*pixel >> 3) & 0xFCU);
                    dma_buf[dma_len++] = (uint8_t)(*pixel << 3);
                    pixel++;
                }
#endif
                pack_elapsed_ms = board_millis() - pack_start_ms;
                if(pack_elapsed_ms > g_lcd_pack_max_ms) {
                    g_lcd_pack_max_ms = pack_elapsed_ms;
                    g_lcd_pack_max_len = dma_len;
                }
                frame_pack_ms += pack_elapsed_ms;
                if(ili9488_dma_start(dma_buf, dma_len) == 0U) {
                    ili9488_write_bytes_polling(dma_buf, dma_len);
                }
                dma_buf_index ^= 1U;
            }
#else
            while(pixel < pixel_end) {
                ili9488_write_color(*pixel);
                pixel++;
            }
#endif
        }
        ili9488_dma_wait_complete();
    }

    spi_wait_idle();
    lcd_cs_high();

#if BOARD_LCD_USE_DMA
    frame_total_ms = board_millis() - frame_start_ms;
    g_lcd_frame_count++;
    g_lcd_frame_bytes = frame_bytes;
    g_lcd_frame_pack_ms = frame_pack_ms;
    g_lcd_frame_dma_wait_ms = g_lcd_dma_wait_total_ms - frame_wait_start_ms;
    g_lcd_frame_total_ms = frame_total_ms;
    g_lcd_frame_chunks = g_lcd_dma_chunks - frame_chunks_start;

    if((g_lcd_frame_log_count < 6U) ||
       (frame_total_ms >= 20U) ||
       ((width >= BOARD_LCD_HOR_RES) && (height >= BOARD_LCD_VER_RES))) {
        if(g_lcd_frame_log_count < 250U) {
            g_lcd_frame_log_count++;
        }
        printf("[LCD-FRAME] px=%lu bytes=%lu chunks=%lu total=%lums pack=%lums wait=%lums rate=%luKB/s colmod=0x%02X\r\n",
               (unsigned long)(width * height),
               (unsigned long)frame_bytes,
               (unsigned long)g_lcd_frame_chunks,
               (unsigned long)g_lcd_frame_total_ms,
               (unsigned long)g_lcd_frame_pack_ms,
               (unsigned long)g_lcd_frame_dma_wait_ms,
               (unsigned long)(frame_total_ms > 0U ? (frame_bytes / frame_total_ms) : 0U),
               (unsigned)BOARD_LCD_COLMOD);
    }
#endif
}

/* R4.0: RGB888 直发路径。LVGL buffer 内存顺序为 [B,G,R]，ILI9488 在 MADCTL bit3=1 时
 * 期望同样的字节序，因此本函数无需做任何颜色重排，仅 memcpy 到 DMA 中转区再 DMA 出去。
 * 与旧的 565→666 拆位路径相比：每像素 3 次位移 + 3 次赋值，被替换为一次连续 memcpy。
 * 中转而非直 DMA-from-LVGL-buf：UI_RAM 在 0x20104000（V3F 让出的 SRAM 分区），DMA1
 * 跨域读取的可靠性未验证；保留 memcpy 中转是稳健的最小步骤。 */
void ili9488_write_rgb888(const uint8_t * colors, uint32_t pixel_count)
{
#if BOARD_LCD_USE_DMA
    uint32_t total_bytes;
    uint32_t remaining;
    const uint8_t * src;
    uint32_t frame_start_ms;
    uint32_t frame_total_ms;
    uint32_t frame_pack_ms = 0U;
    uint32_t frame_wait_start_ms;
    uint32_t frame_chunks_start;
    uint8_t dma_buf_index = 0U;
#endif

    if((colors == NULL) || (pixel_count == 0U)) {
        return;
    }

#if BOARD_LCD_USE_DMA
    total_bytes = pixel_count * 3U;
    remaining = total_bytes;
    src = colors;
    frame_start_ms = board_millis();
    frame_wait_start_ms = g_lcd_dma_wait_total_ms;
    frame_chunks_start = g_lcd_dma_chunks;

    lcd_cs_low();
    lcd_dc_data();

    while(remaining > 0U) {
        uint8_t * dma_buf = g_lcd_dma_buf[dma_buf_index];
        uint32_t chunk = (remaining > BOARD_LCD_DMA_BUF_BYTES) ? BOARD_LCD_DMA_BUF_BYTES : remaining;
        uint32_t pack_start_ms;
        uint32_t pack_elapsed_ms;

        /* DMA 单次发送必须落在像素边界（每像素 3 字节）。BOARD_LCD_DMA_BUF_BYTES=32760
         * 是 3 的倍数，正常情况下 chunk 已对齐；保留兜底防止以后改值。 */
        chunk -= (chunk % 3U);
        if(chunk == 0U) {
            chunk = remaining;
        }

        pack_start_ms = board_millis();
        memcpy(dma_buf, src, chunk);
        pack_elapsed_ms = board_millis() - pack_start_ms;
        if(pack_elapsed_ms > g_lcd_pack_max_ms) {
            g_lcd_pack_max_ms = pack_elapsed_ms;
            g_lcd_pack_max_len = chunk;
        }
        frame_pack_ms += pack_elapsed_ms;

        if(ili9488_dma_start(dma_buf, chunk) == 0U) {
            ili9488_write_bytes_polling(dma_buf, chunk);
        }

        src += chunk;
        remaining -= chunk;
        dma_buf_index ^= 1U;
    }
    ili9488_dma_wait_complete();
    spi_wait_idle();
    lcd_cs_high();

    frame_total_ms = board_millis() - frame_start_ms;
    g_lcd_frame_count++;
    g_lcd_frame_bytes = total_bytes;
    g_lcd_frame_pack_ms = frame_pack_ms;
    g_lcd_frame_dma_wait_ms = g_lcd_dma_wait_total_ms - frame_wait_start_ms;
    g_lcd_frame_total_ms = frame_total_ms;
    g_lcd_frame_chunks = g_lcd_dma_chunks - frame_chunks_start;

    if((g_lcd_frame_log_count < 6U) ||
       (frame_total_ms >= 20U) ||
       (pixel_count >= (BOARD_LCD_HOR_RES * BOARD_LCD_VER_RES))) {
        if(g_lcd_frame_log_count < 250U) {
            g_lcd_frame_log_count++;
        }
        printf("[LCD-FRAME] px=%lu bytes=%lu chunks=%lu total=%lums pack=%lums wait=%lums rate=%luKB/s colmod=0x%02X mode=RGB888\r\n",
               (unsigned long)pixel_count,
               (unsigned long)total_bytes,
               (unsigned long)g_lcd_frame_chunks,
               (unsigned long)g_lcd_frame_total_ms,
               (unsigned long)g_lcd_frame_pack_ms,
               (unsigned long)g_lcd_frame_dma_wait_ms,
               (unsigned long)(frame_total_ms > 0U ? (total_bytes / frame_total_ms) : 0U),
               (unsigned)BOARD_LCD_COLMOD);
    }
#else
    /* 非 DMA 兜底：逐字节轮询。仅用于调试，性能极差。 */
    uint32_t i;
    uint32_t byte_count = pixel_count * 3U;
    lcd_cs_low();
    lcd_dc_data();
    for(i = 0U; i < byte_count; i++) {
        (void)spi_transfer8(colors[i]);
    }
    spi_wait_idle();
    lcd_cs_high();
#endif
}
