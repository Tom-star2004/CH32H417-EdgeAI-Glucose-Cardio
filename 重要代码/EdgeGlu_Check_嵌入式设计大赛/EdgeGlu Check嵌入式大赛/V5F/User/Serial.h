#ifndef __SERIAL_H
#define __SERIAL_H

void UART1_Init(void);   /* 调试输出: USART1 PA9(TX) AF7 */
void UART2_Init(void);   /* 语音模块: USART2 PA2(TX)/PA3(RX) AF7 */
void UART3_Init(void);   /* ESP8266: USART3 PB10(TX)/PB11(RX) AF7 */
void ESP_SendString(char *String);

#endif
