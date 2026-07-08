#include "debug.h"
#include "LED.h"

/*============================================================
 * CH32H417 LED 驱动移植说明:
 *   RCC_APB2PeriphClockCmd(RCC_APB2Periph_GPIOA) →
 *   RCC_HB2PeriphClockCmd(RCC_HB2Periph_GPIOA)
 *   GPIO_Speed_50MHz → GPIO_Speed_Very_High
 *   引脚保持: PA6(LED1), PA1(LED1_Turn), PA2(LED2)
 *============================================================*/

void LED_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;

    /* CH32H417: GPIO 时钟在 HB2 总线 */
    RCC_HB2PeriphClockCmd(RCC_HB2Periph_GPIOA, ENABLE);

    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_Out_PP;
    GPIO_InitStructure.GPIO_Pin   = GPIO_Pin_6;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_Very_High;
    GPIO_Init(GPIOA, &GPIO_InitStructure);

    GPIO_SetBits(GPIOA, GPIO_Pin_6);
}

void LED_ON(void)
{
    GPIO_SetBits(GPIOA, GPIO_Pin_6);
}

void LED_OFF(void)
{
    GPIO_ResetBits(GPIOA, GPIO_Pin_6);
}

void LED1_Turn(void)
{
    if (GPIO_ReadOutputDataBit(GPIOA, GPIO_Pin_1) == 0)
        GPIO_SetBits(GPIOA, GPIO_Pin_1);
    else
        GPIO_ResetBits(GPIOA, GPIO_Pin_1);
}

void LED2_ON(void)
{
    GPIO_ResetBits(GPIOA, GPIO_Pin_2);
}

void LED2_OFF(void)
{
    GPIO_SetBits(GPIOA, GPIO_Pin_2);
}

void LED2_Turn(void)
{
    if (GPIO_ReadOutputDataBit(GPIOA, GPIO_Pin_2) == 0)
        GPIO_SetBits(GPIOA, GPIO_Pin_2);
    else
        GPIO_ResetBits(GPIOA, GPIO_Pin_2);
}
