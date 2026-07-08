/*
 * ei_classifier_porting_ch32.cpp
 * Edge Impulse SDK 移植层 - CH32H417 RISC-V V5F 核
 *
 * 实现 edge-impulse-sdk/porting/ei_classifier_porting.h 声明的所有接口
 */

#include "edge-impulse-sdk/porting/ei_classifier_porting.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

/* CH32 系统头（通过 C 链接引入，避免 C++ 名称修饰） */
extern "C" {
#include "debug.h"
}

/* =========================================================
 * 使用 TIM3 1ms tick (main.c 中的 uwtick) 做定时
 * 避免使用 mcycleh CSR（CH32H417 V5F 可能触发非法指令陷阱）
 * ========================================================= */
extern "C" { extern unsigned long int uwtick; }  /* main.c TIM3 1ms 递增 */

/* =========================================================
 * EI porting 接口实现
 * ========================================================= */

EI_IMPULSE_ERROR ei_run_impulse_check_canceled(void)
{
    return EI_IMPULSE_OK;
}

EI_IMPULSE_ERROR ei_sleep(int32_t time_ms)
{
    Delay_Ms((uint32_t)time_ms);
    return EI_IMPULSE_OK;
}

uint64_t ei_read_timer_us(void)
{
    return (uint64_t)uwtick * 1000ULL;
}

uint64_t ei_read_timer_ms(void)
{
    return (uint64_t)uwtick;
}

void ei_putchar(char c)
{
    putchar(c);
}

void ei_printf(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
}

void ei_printf_float(float f)
{
    printf("%.5f", f);
}

void *ei_malloc(size_t size)
{
    return malloc(size);
}

void *ei_calloc(size_t nitems, size_t size)
{
    return calloc(nitems, size);
}

void ei_free(void *ptr)
{
    free(ptr);
}

void ei_serial_set_baudrate(int baudrate)
{
    (void)baudrate; /* CH32 波特率在初始化时配置，此处忽略 */
}
