#ifndef __AD8232_H
#define __AD8232_H

/* CH32H417 移植: 将 ch32v30x.h 替换为 ch32h417.h */
#include "ch32h417.h"

/*============================================================
 * 硬件引脚定义 (与原 CH32V307 工程保持一致)
 * ECG 模拟输入:  PA1  (ADC_Channel_1)
 * LO+ 导联检测: PC4  (输入上拉)
 * LO- 导联检测: PC5  (输入上拉)
 * SDN 关断控制: PC6  (推挽输出)
 *============================================================*/
#define AD8232_ADC_PORT         GPIOA
#define AD8232_ADC_PIN          GPIO_Pin_1
#define AD8232_ADC_CHANNEL      ADC_Channel_1
/* CH32H417: GPIO 时钟和 ADC1 均在 HB2 总线 */
#define AD8232_ADC_GPIO_CLK     RCC_HB2Periph_GPIOA
#define AD8232_ADC1_CLK         RCC_HB2Periph_ADC1

/* LO+ 导联脱落检测引脚 */
#define AD8232_LO_P_PORT        GPIOC
#define AD8232_LO_P_PIN         GPIO_Pin_4
#define AD8232_LO_P_GPIO_CLK    RCC_HB2Periph_GPIOC

/* LO- 导联脱落检测引脚 */
#define AD8232_LO_N_PORT        GPIOC
#define AD8232_LO_N_PIN         GPIO_Pin_5
#define AD8232_LO_N_GPIO_CLK    RCC_HB2Periph_GPIOC

/* SDN 关断控制引脚 */
#define AD8232_SDN_PORT         GPIOC
#define AD8232_SDN_PIN          GPIO_Pin_6
#define AD8232_SDN_GPIO_CLK     RCC_HB2Periph_GPIOC

/* 读取导联状态宏: 返回 Bit_SET 表示导联脱落 */
#define AD8232_GET_LO_P()       GPIO_ReadInputDataBit(AD8232_LO_P_PORT, AD8232_LO_P_PIN)
#define AD8232_GET_LO_N()       GPIO_ReadInputDataBit(AD8232_LO_N_PORT, AD8232_LO_N_PIN)

/* SDN 引脚控制宏: HIGH=关断芯片, LOW=使能芯片 */
#define AD8232_SDN_HIGH()       GPIO_SetBits(AD8232_SDN_PORT, AD8232_SDN_PIN)
#define AD8232_SDN_LOW()        GPIO_ResetBits(AD8232_SDN_PORT, AD8232_SDN_PIN)

/*============================================================
 * 采样参数
 * TIM4 预分频和周期在运行时根据 SystemCoreClock 动态计算
 * 目标采样率: 500Hz (每 2ms 采样一次)
 * ECG 缓冲区大小: 1024 点 (约 2 秒数据)
 * RR 间期缓冲区: 64 个心跳间隔
 *============================================================*/
#define AD8232_SAMPLE_RATE      500    /* 采样率, 单位 Hz */
#define ECG_BUFFER_SIZE         1024   /* ECG 原始数据缓冲区大小 */
#define RR_BUFFER_SIZE          64     /* RR 间期缓冲区大小 */

/*============================================================
 * 导联状态标志位定义
 * AD8232_LEAD_OK       = 0: 导联连接正常
 * AD8232_LEAD_OFF_PLUS = 1: LO+ 导联脱落
 * AD8232_LEAD_OFF_MINUS= 2: LO- 导联脱落
 * AD8232_LEAD_OFF_BOTH = 3: 两路导联均脱落
 *============================================================*/
#define AD8232_LEAD_OK          0
#define AD8232_LEAD_OFF_PLUS    1
#define AD8232_LEAD_OFF_MINUS   2
#define AD8232_LEAD_OFF_BOTH    3

/*============================================================
 * 数据结构定义
 *============================================================*/

/* HRV (心率变异性) 计算结果结构体 */
typedef struct {
    uint16_t rr_mean_ms;      /* RR 间期均值 (ms) */
    uint16_t rr_std_ms;       /* RR 间期标准差 (ms) */
    uint16_t rmssd_ms;        /* 相邻 RR 间期差值均方根 RMSSD (ms) */
    uint8_t  pnn50_pct;       /* 相邻 RR 差值 >50ms 的百分比 pNN50 (%) */
    uint16_t heart_rate_bpm;  /* 由 RR 均值换算的心率 (bpm) */
    uint8_t  valid;           /* 数据有效标志: 1=有效, 0=无效 */
} AD8232_HRV_t;

/* 导联状态结构体 */
typedef struct {
    uint8_t status;           /* 状态字节: 0=正常, 1=LO+脱落, 2=LO-脱落, 3=全部脱落 */
    uint8_t lead_connected;   /* 导联连接标志: 1=已连接, 0=脱落 */
} AD8232_LeadStatus_t;

/*============================================================
 * 函数声明
 *============================================================*/

/* 初始化/启动/停止/复位 */
void AD8232_Init(void);
void AD8232_Start(void);
void AD8232_Stop(void);
void AD8232_Reset(void);

/* 数据读取接口 */
uint16_t            AD8232_GetAdcValue(void);       /* 获取单次 ADC 原始值 */
int16_t             AD8232_GetFilteredValue(void);  /* 获取高通滤波后的 ECG 值 */
AD8232_LeadStatus_t AD8232_GetLeadStatus(void);     /* 获取导联连接状态 */
uint16_t            AD8232_GetBufferCount(void);    /* 获取已采样点数 */
void                AD8232_ReadBuffer(uint16_t *buffer, uint16_t *length); /* 读取原始缓冲区 */

/* HRV 及心率接口 */
AD8232_HRV_t AD8232_GetHRV(void);          /* 获取 HRV 完整结果 */
uint16_t     AD8232_GetHeartRate(void);    /* 获取心率 (bpm) */
uint32_t     AD8232_GetRRInterval(void);   /* 获取 RR 间期均值 (ms) */
uint8_t      AD8232_GetSignalQuality(void);/* 获取信号质量评分 (0~100) */

/* 调试打印 */
void AD8232_DebugPrint(void);

#endif
