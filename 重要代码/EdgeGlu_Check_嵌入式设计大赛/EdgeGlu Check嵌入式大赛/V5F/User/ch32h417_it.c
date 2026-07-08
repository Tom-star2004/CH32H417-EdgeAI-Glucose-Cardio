/********************************** (C) COPYRIGHT *******************************
* File Name          : ch32h417_it.c
* Description        : Main Interrupt Service Routines.
*                      移植自 CH32V307 code_1 工程, 适配 CH32H417
*
* 中断分工:
*   NMI_Handler       - 本文件
*   HardFault_Handler - 本文件
*   USART2_IRQHandler - 本文件 (K230 数据接收占位, 当前仅清标志)
*   TIM3_IRQHandler   - main.c  (1ms 系统心跳)
*   TIM4_IRQHandler   - AD8232.c (500Hz ECG 采样)
*   USART3_IRQHandler - main.c  (ESP8266 数据接收)
********************************************************************************/
#include "ch32h417_it.h"
#include "board_config.h"
#include "voice_module.h"

void NMI_Handler(void)       __attribute__((interrupt("WCH-Interrupt-fast")));
void HardFault_Handler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void USART2_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void TIM6_IRQHandler(void)   __attribute__((interrupt("WCH-Interrupt-fast")));

/*********************************************************************
 * @fn      NMI_Handler
 *********************************************************************/
void NMI_Handler(void)
{
    while (1) { }
}

/*********************************************************************
 * @fn      HardFault_Handler
 *********************************************************************/
void HardFault_Handler(void)
{
    printf("[FAULT] HardFault, system halted\r\n");
    while (1) { }
}

/*********************************************************************
 * @fn      USART2_IRQHandler
 * @brief   USART2 中断 - 接收 K230 数据 (当前仅清除中断标志)
 *          如需处理 K230 数据请在此处添加逻辑
 *********************************************************************/
void USART2_IRQHandler(void)
{
    if (USART_GetITStatus(USART2, USART_IT_RXNE) == SET)
    {
        voice_module_rx_byte((uint8_t)USART_ReceiveData(USART2));
        USART_ClearITPendingBit(USART2, USART_IT_RXNE);
    }
}

void TIM6_IRQHandler(void)
{
    board_lvgl_tick_handler();
}
