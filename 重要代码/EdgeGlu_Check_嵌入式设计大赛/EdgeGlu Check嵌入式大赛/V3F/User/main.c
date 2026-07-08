/********************************** (C) COPYRIGHT *******************************
 * 文件名称  : main.c (V3F 核心)
 * 功能描述  : V3F 只负责上电唤醒 V5F 主核，然后进入低功耗等待
 *             所有应用逻辑均在 V5F 运行
 ********************************************************************************/
#include "debug.h"

int main(void)
{
    SystemInit();
    SystemAndCoreClockUpdate();

    /* 唤醒 V5F 主核，让它从 0x00010000 开始执行 */
    NVIC_WakeUp_V5F(Core_V5F_StartAddr);

    /* V3F 进入低功耗，不再做任何事 */
    while (1)
    {
        
        __asm volatile ("wfi");
    }
}
