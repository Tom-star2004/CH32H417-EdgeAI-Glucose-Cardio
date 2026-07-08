#include "board_config.h"

#include "lvgl.h"

static volatile uint32_t g_board_millis = 0;

void board_lvgl_tick_init(void)
{
    TIM_TimeBaseInitTypeDef tim_init = {0};

    RCC_HB1PeriphClockCmd(RCC_HB1Periph_TIM6, ENABLE);

    tim_init.TIM_Prescaler = (uint16_t)((HCLKClock / 1000000U) - 1U);
    tim_init.TIM_Period = 1000U - 1U;
    tim_init.TIM_ClockDivision = TIM_CKD_DIV1;
    tim_init.TIM_CounterMode = TIM_CounterMode_Up;
    TIM_TimeBaseInit(TIM6, &tim_init);

    TIM_ClearITPendingBit(TIM6, TIM_IT_Update);
    TIM_ITConfig(TIM6, TIM_IT_Update, ENABLE);
    NVIC_SetPriority(TIM6_IRQn, 1);
    NVIC_EnableIRQ(TIM6_IRQn);
    TIM_Cmd(TIM6, ENABLE);
}

void board_lvgl_tick_handler(void)
{
    if(TIM_GetITStatus(TIM6, TIM_IT_Update) != RESET) {
        TIM_ClearITPendingBit(TIM6, TIM_IT_Update);
        g_board_millis++;
        lv_tick_inc(1);
    }
}

uint32_t board_millis(void)
{
    return g_board_millis;
}
