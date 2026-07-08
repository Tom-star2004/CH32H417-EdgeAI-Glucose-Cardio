#include "AD8232.h"
#include "debug.h"
#include <math.h>
#include <stdlib.h>

/*============================================================
 * CH32H417 移植说明:
 *   1. RCC_APB2PeriphClockCmd → RCC_HB2PeriphClockCmd  (GPIO/ADC 时钟)
 *   2. RCC_APB1PeriphClockCmd → RCC_HB1PeriphClockCmd  (TIM4 时钟)
 *   3. GPIO_Speed_50MHz       → GPIO_Speed_Very_High    (GPIO 最高速)
 *   4. ADC_InitTypeDef 新增两个字段:
 *        ADC_OutputBuffer = ADC_OutputBuffer_Disable
 *        ADC_Pga          = ADC_Pga_1
 *   5. ADC 采样时间常量:
 *        ADC_SampleTime_239Cycles5 → ADC_SampleTime_CyclesMode7
 *   6. TIM4 预分频动态计算: prescaler = SystemCoreClock/1000000 - 1
 *      使定时器基频为 1MHz，周期设 2000-1 → 500Hz
 *   7. ADC 校准 API 在 CH32H417 中仍然存在，保持不变
 *   8. 引脚保持: PA1(ADC), PC4(LO+), PC5(LO-), PC6(SDN)
 *============================================================*/

/* ============ 模块内部静态变量 ============ */
static uint16_t ecg_raw_buffer[ECG_BUFFER_SIZE];    /* ECG 原始 ADC 采样缓冲区 */
static volatile uint16_t ecg_write_idx   = 0;       /* 缓冲区写指针 */
static volatile uint16_t ecg_sample_count = 0;      /* 已采样点总数 */

static uint32_t rr_buffer[RR_BUFFER_SIZE];           /* RR 间期存储数组 (ms) */
static volatile uint16_t rr_write_idx = 0;           /* RR 缓冲区写指针 */
static volatile uint16_t rr_count     = 0;           /* 已检测到的 RR 间期数量 */

static volatile int32_t  ecg_filtered    = 0;        /* 高通滤波后的 ECG 值 */
static volatile int16_t  ecg_threshold   = 500;      /* 自适应 R 波检测阈值 */
static volatile uint32_t last_peak_time  = 0;        /* 上一次 R 波峰值时刻 (ms) */
static volatile uint8_t  r_peak_detected = 0;        /* R 波正在上升沿标志 */

static AD8232_HRV_t hrv_result = {0};                /* HRV 计算结果 */

/* ============ 滤波器及峰值检测相关宏 ============ */
#define HP_ALPHA              0.95f    /* 一阶高通滤波系数 (决定截止频率 ~0.5Hz) */
#define R_PEAK_MIN_INTERVAL   250      /* 相邻两个 R 波最短间隔 (ms), 防止误检 */
#define R_PEAK_WINDOW         50       /* R 波搜索窗口 (ms) */
#define R_PEAK_THRESHOLD_INIT 500      /* R 波检测初始阈值 */

/*============================================================
 * GPIO 初始化
 * 配置 PA1 (模拟输入), PC4/PC5 (导联检测输入上拉), PC6 (推挽输出)
 *============================================================*/
static void AD8232_GPIO_Init(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;

    /* CH32H417: GPIO 时钟均在 HB2 总线, 同时使能所有用到的 GPIO 端口时钟 */
    RCC_HB2PeriphClockCmd(AD8232_ADC_GPIO_CLK | AD8232_LO_P_GPIO_CLK |
                          AD8232_LO_N_GPIO_CLK | AD8232_SDN_GPIO_CLK, ENABLE);

    /* PA1: 模拟输入, 用于 ADC1_CH1 采集 ECG 信号 */
    GPIO_InitStructure.GPIO_Pin  = AD8232_ADC_PIN;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_AIN;
    GPIO_Init(AD8232_ADC_PORT, &GPIO_InitStructure);

    /* PC4: LO+ 导联脱落检测, 配置为输入上拉 */
    GPIO_InitStructure.GPIO_Pin  = AD8232_LO_P_PIN;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_IPU;
    GPIO_Init(AD8232_LO_P_PORT, &GPIO_InitStructure);

    /* PC5: LO- 导联脱落检测, 配置为输入上拉 */
    GPIO_InitStructure.GPIO_Pin  = AD8232_LO_N_PIN;
    GPIO_InitStructure.GPIO_Mode = GPIO_Mode_IPU;
    GPIO_Init(AD8232_LO_N_PORT, &GPIO_InitStructure);

    /* PC6: SDN 关断控制, 推挽输出 (CH32H417 使用 GPIO_Speed_Very_High) */
    GPIO_InitStructure.GPIO_Pin   = AD8232_SDN_PIN;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_Out_PP;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_Very_High;   /* 原: GPIO_Speed_50MHz */
    GPIO_Init(AD8232_SDN_PORT, &GPIO_InitStructure);
}

/*============================================================
 * ADC 初始化 (软件触发, 500Hz 由 TIM4 中断周期性触发)
 * ADC1 配置为单次转换模式, 通道 1 (PA1)
 *============================================================*/
static void AD8232_ADC_Init(void)
{
    ADC_InitTypeDef ADC_InitStructure;

    /* CH32H417: ADC1 时钟在 HB2 总线 */
    RCC_HB2PeriphClockCmd(AD8232_ADC1_CLK, ENABLE);

    ADC_InitStructure.ADC_Mode               = ADC_Mode_Independent;        /* 独立模式 */
    ADC_InitStructure.ADC_ScanConvMode       = DISABLE;                     /* 单通道, 不扫描 */
    ADC_InitStructure.ADC_ContinuousConvMode = DISABLE;                     /* 单次转换 */
    ADC_InitStructure.ADC_ExternalTrigConv   = ADC_ExternalTrigConv_None;   /* 软件触发 */
    ADC_InitStructure.ADC_DataAlign          = ADC_DataAlign_Right;         /* 数据右对齐 */
    ADC_InitStructure.ADC_NbrOfChannel       = 1;                           /* 1 个转换通道 */
    /* CH32H417 新增字段: 禁用输出缓冲, PGA 增益 x1 */
    ADC_InitStructure.ADC_OutputBuffer       = ADC_OutputBuffer_Disable;
    ADC_InitStructure.ADC_Pga                = ADC_Pga_1;
    ADC_Init(ADC1, &ADC_InitStructure);

    /* CH32H417 采样时间: CyclesMode7 对应最长采样时间, 等效原 239.5 周期 */
    ADC_RegularChannelConfig(ADC1, AD8232_ADC_CHANNEL, 1, ADC_SampleTime_CyclesMode7);

    ADC_Cmd(ADC1, ENABLE);

    /* ADC 校准流程 (CH32H417 保留此 API) */
    ADC_ResetCalibration(ADC1);
    while (ADC_GetResetCalibrationStatus(ADC1));
    ADC_StartCalibration(ADC1);
    while (ADC_GetCalibrationStatus(ADC1));
}

/*============================================================
 * TIM4 初始化 (产生 500Hz 定时中断, 触发 ECG 采样)
 *
 * CH32H417 动态计算预分频 (适配任意主频):
 *   prescaler = SystemCoreClock / 1000000 - 1  → 定时器时钟基频 1MHz
 *   period    = 2000 - 1                        → 1MHz / 2000 = 500Hz
 *============================================================*/
static void AD8232_TIM4_Init(void)
{
    TIM_TimeBaseInitTypeDef TIM_InitStructure;

    /* CH32H417: TIM4 时钟在 HB1 总线 */
    RCC_HB1PeriphClockCmd(RCC_HB1Periph_TIM4, ENABLE);

    /* 动态计算预分频值, 使定时器计数基频固定为 1MHz */
    TIM_InitStructure.TIM_Prescaler     = (uint16_t)(SystemCoreClock / 1000000) - 1;
    TIM_InitStructure.TIM_Period        = 2000 - 1;    /* 1MHz / 2000 = 500Hz */
    TIM_InitStructure.TIM_ClockDivision = TIM_CKD_DIV1;
    TIM_InitStructure.TIM_CounterMode   = TIM_CounterMode_Up;
    TIM_InitStructure.TIM_RepetitionCounter = 0;
    TIM_TimeBaseInit(TIM4, &TIM_InitStructure);

    /* 使能定时器更新中断 */
    TIM_ITConfig(TIM4, TIM_IT_Update, ENABLE);

    /* CH32H417: 用 NVIC_SetPriority + NVIC_EnableIRQ 替代 NVIC_Init */
    NVIC_SetPriority(TIM4_IRQn, 0x10);
    NVIC_EnableIRQ(TIM4_IRQn);

    TIM_Cmd(TIM4, ENABLE);
}

/*============================================================
 * 一阶高通滤波器 (去除 ECG 基线漂移)
 * 差分方程: y[n] = α * (y[n-1] + x[n] - x[n-1])
 * 截止频率约 0.5Hz (α = 0.95, fs = 500Hz)
 *============================================================*/
static int32_t AD8232_HPFilter(int32_t input)
{
    static int32_t x_prev = 0;   /* 上一次输入值 */
    static int32_t y_prev = 0;   /* 上一次输出值 */
    int32_t output = (int32_t)(HP_ALPHA * (y_prev + input - x_prev));
    x_prev = input;
    y_prev = output;
    return output;
}

/*============================================================
 * R 波峰值检测算法
 * 采用自适应阈值: 检测到 R 波后动态调整阈值 (7/8 加权平均)
 * 非峰值区域缓慢降低阈值 (99/100 加权平均)
 * 有效 RR 间期范围: 300ms ~ 2000ms (对应心率 30~200 bpm)
 *============================================================*/
static void AD8232_DetectRPeak(uint32_t sample_idx)
{
    /* 将采样点索引换算为毫秒时刻 */
    uint32_t current_time = (sample_idx * 1000) / AD8232_SAMPLE_RATE;

    if (ecg_filtered > ecg_threshold)
    {
        /* 未处于峰值状态且距上次峰值超过最短间隔, 判定为新 R 波 */
        if (!r_peak_detected && (current_time - last_peak_time) > R_PEAK_MIN_INTERVAL)
        {
            r_peak_detected = 1;
            if (last_peak_time > 0)
            {
                uint32_t rr_interval = current_time - last_peak_time;
                /* 仅保存生理合理范围内的 RR 间期 */
                if (rr_interval >= 300 && rr_interval <= 2000)
                {
                    rr_buffer[rr_write_idx] = rr_interval;
                    rr_write_idx = (rr_write_idx + 1) % RR_BUFFER_SIZE;
                    if (rr_count < RR_BUFFER_SIZE) rr_count++;
                    /* 自适应阈值: 向当前峰值靠拢 */
                    ecg_threshold = (ecg_threshold * 7 + ecg_filtered) / 8;
                }
            }
            last_peak_time = current_time;
        }
    }
    else
    {
        /* 信号低于阈值, 复位峰值检测标志 */
        r_peak_detected = 0;
        /* 阈值缓慢下降, 适应信号幅度变化 */
        if (ecg_filtered > 0)
            ecg_threshold = (ecg_threshold * 99 + ecg_filtered) / 100;
    }
}

/*============================================================
 * HRV (心率变异性) 参数计算
 * 需要至少 10 个 RR 间期才能进行有效计算
 * 计算指标:
 *   rr_mean  - RR 间期均值
 *   rr_std   - RR 间期标准差 (SDNN)
 *   rmssd    - 相邻 RR 差值均方根
 *   pnn50    - 相邻 RR 差值 > 50ms 的比例
 *   heart_rate - 由 RR 均值推算的心率
 *============================================================*/
static void AD8232_CalculateHRV(void)
{
    /* 数据量不足时标记无效并退出 */
    if (rr_count < 10) { hrv_result.valid = 0; return; }

    /* 计算 RR 均值 */
    uint32_t rr_sum = 0;
    for (uint16_t i = 0; i < rr_count; i++) rr_sum += rr_buffer[i];
    uint32_t rr_mean = rr_sum / rr_count;

    /* 计算 RR 标准差 (SDNN) */
    uint32_t rr_var_sum = 0;
    for (uint16_t i = 0; i < rr_count; i++)
    {
        int32_t diff = (int32_t)rr_buffer[i] - (int32_t)rr_mean;
        rr_var_sum += diff * diff;
    }
    uint32_t rr_std = (rr_count > 1) ? (uint32_t)sqrt((double)(rr_var_sum / (rr_count - 1))) : 0;

    /* 计算 RMSSD 和 pNN50 */
    uint32_t rmssd_sum   = 0;
    uint16_t pnn50_count = 0;
    for (uint16_t i = 1; i < rr_count; i++)
    {
        int32_t diff = (int32_t)rr_buffer[i] - (int32_t)rr_buffer[i - 1];
        rmssd_sum += diff * diff;
        if (abs(diff) > 50) pnn50_count++;
    }
    uint32_t rmssd = (rr_count > 1) ? (uint32_t)sqrt((double)(rmssd_sum / (rr_count - 1))) : 0;
    uint8_t  pnn50 = (rr_count > 1) ? (uint8_t)((pnn50_count * 100) / (rr_count - 1)) : 0;

    /* 由 RR 均值换算心率: 60000ms / RR_mean(ms) = bpm */
    uint16_t heart_rate = (rr_mean > 0) ? (uint16_t)(60000 / rr_mean) : 0;

    /* 写入结果结构体 */
    hrv_result.rr_mean_ms    = (uint16_t)rr_mean;
    hrv_result.rr_std_ms     = (uint16_t)rr_std;
    hrv_result.rmssd_ms      = (uint16_t)rmssd;
    hrv_result.pnn50_pct     = pnn50;
    hrv_result.heart_rate_bpm = heart_rate;
    hrv_result.valid          = 1;
}

/*============================================================
 * TIM4 中断服务程序 (500Hz ECG 采样)
 * 每次中断: 软件触发 ADC → 等待转换完成 → 读值 → 存缓冲
 *           → 高通滤波 → R 波检测 → 每秒计算一次 HRV
 * 注意: 此函数声明在 ch32h417_it.c 中, 这里是具体实现
 *============================================================*/
void TIM4_IRQHandler(void) __attribute__((interrupt("WCH-Interrupt-fast")));
void TIM4_IRQHandler(void)
{
    if (TIM_GetITStatus(TIM4, TIM_IT_Update) != RESET)
    {
        TIM_ClearITPendingBit(TIM4, TIM_IT_Update);

        /* 软件触发 ADC 单次转换并等待完成 */
        ADC_SoftwareStartConvCmd(ADC1, ENABLE);
        while (!ADC_GetFlagStatus(ADC1, ADC_FLAG_EOC));

        /* 读取 ADC 转换结果并存入环形缓冲区 */
        uint16_t adc_value = ADC_GetConversionValue(ADC1);
        ecg_raw_buffer[ecg_write_idx] = adc_value;
        ecg_write_idx = (ecg_write_idx + 1) % ECG_BUFFER_SIZE;
        ecg_sample_count++;

        /* 高通滤波: 去除基线漂移, 偏移量 2048 对应 12bit ADC 中点 */
        int32_t filtered = AD8232_HPFilter((int32_t)adc_value - 2048);
        ecg_filtered = filtered + 2048;

        /* 每隔 2 个采样点做一次 R 波检测 (等效 250Hz 检测频率) */
        if (ecg_sample_count % 2 == 0)
            AD8232_DetectRPeak(ecg_sample_count / 2);

        /* 每累积 500 个采样点 (1 秒) 计算一次 HRV */
        if (ecg_sample_count >= AD8232_SAMPLE_RATE)
        {
            ecg_sample_count = 0;
            AD8232_CalculateHRV();
        }
    }
}

/*============================================================
 * 公共接口实现
 *============================================================*/

/* 初始化 AD8232 模块: GPIO → ADC → TIM4 → 使能芯片 → 清零变量 */
void AD8232_Init(void)
{
    printf("[AD8232] Initializing...\r\n");
    AD8232_GPIO_Init();
    printf("[AD8232] GPIO init OK\r\n");
    AD8232_ADC_Init();
    printf("[AD8232] ADC init OK\r\n");
    AD8232_TIM4_Init();
    printf("[AD8232] TIM4 init OK (500Hz)\r\n");
    AD8232_SDN_LOW();   /* 拉低 SDN, 使能 AD8232 芯片 */
    printf("[AD8232] SDN enabled\r\n");

    /* 清零所有计数器和状态变量 */
    ecg_write_idx    = 0;
    ecg_sample_count = 0;
    rr_write_idx     = 0;
    rr_count         = 0;
    last_peak_time   = 0;
    r_peak_detected  = 0;
    ecg_threshold    = R_PEAK_THRESHOLD_INIT;
    printf("[AD8232] Init complete\r\n");
}

/* 启动采样: 使能 TIM4 中断 */
void AD8232_Start(void)  { TIM_Cmd(TIM4, ENABLE);  printf("[AD8232] Started\r\n"); }

/* 停止采样: 禁用 TIM4 中断 */
void AD8232_Stop(void)   { TIM_Cmd(TIM4, DISABLE); printf("[AD8232] Stopped\r\n"); }

/* 复位模块: 短暂关断芯片并清除缓冲区 */
void AD8232_Reset(void)
{
    AD8232_SDN_HIGH();   /* 关断芯片 */
    Delay_Ms(10);
    AD8232_SDN_LOW();    /* 重新使能芯片 */
    rr_write_idx     = 0;
    rr_count         = 0;
    ecg_write_idx    = 0;
    ecg_sample_count = 0;
    last_peak_time   = 0;
}

/* 单次软件触发 ADC 采样并返回原始值 */
uint16_t AD8232_GetAdcValue(void)
{
    ADC_SoftwareStartConvCmd(ADC1, ENABLE);
    while (!ADC_GetFlagStatus(ADC1, ADC_FLAG_EOC));
    return ADC_GetConversionValue(ADC1);
}

/* 获取最新高通滤波后的 ECG 值 */
int16_t AD8232_GetFilteredValue(void) { return (int16_t)ecg_filtered; }

/* 获取当前导联连接状态 */
AD8232_LeadStatus_t AD8232_GetLeadStatus(void)
{
    AD8232_LeadStatus_t status;
    uint8_t lo_p = AD8232_GET_LO_P();
    uint8_t lo_n = AD8232_GET_LO_N();
    status.status = 0;
    if (lo_p == Bit_SET) status.status |= AD8232_LEAD_OFF_PLUS;
    if (lo_n == Bit_SET) status.status |= AD8232_LEAD_OFF_MINUS;
    status.lead_connected = (status.status == AD8232_LEAD_OK) ? 1 : 0;
    return status;
}

/* 获取当前缓冲区写指针 (等效已缓存点数) */
uint16_t AD8232_GetBufferCount(void) { return ecg_write_idx; }

/* 将缓冲区数据复制到外部 buffer, length 返回实际复制点数 */
void AD8232_ReadBuffer(uint16_t *buffer, uint16_t *length)
{
    uint16_t count = 0;
    uint16_t idx   = ecg_write_idx;
    if (idx > 0)
    {
        for (uint16_t i = 0; i < idx; i++) { buffer[i] = ecg_raw_buffer[i]; count++; }
    }
    *length = count;
}

/* 获取完整 HRV 计算结果结构体 */
AD8232_HRV_t AD8232_GetHRV(void)        { return hrv_result; }

/* 获取当前心率 (bpm), 由 HRV 计算得出 */
uint16_t     AD8232_GetHeartRate(void)   { return hrv_result.heart_rate_bpm; }

/* 获取 RR 间期均值 (ms) */
uint32_t     AD8232_GetRRInterval(void)  { return hrv_result.rr_mean_ms; }

/*
 * 信号质量评分 (0~100)
 * 基础分 50, 心率在 40~120 bpm 范围内 +30, RMSSD 在 10~150 范围内 +20
 */
uint8_t AD8232_GetSignalQuality(void)
{
    if (hrv_result.valid == 0) return 0;
    uint8_t quality = 50;
    if (hrv_result.heart_rate_bpm >= 40 && hrv_result.heart_rate_bpm <= 120) quality += 30;
    if (hrv_result.rmssd_ms >= 10 && hrv_result.rmssd_ms <= 150) quality += 20;
    return (quality > 100) ? 100 : quality;
}

/* 串口打印调试信息: 导联状态和 HRV 数据 */
void AD8232_DebugPrint(void)
{
    AD8232_LeadStatus_t lead = AD8232_GetLeadStatus();
    printf("[AD8232] Lead: %s\r\n", lead.lead_connected ? "Connected" : "Off");
    if (hrv_result.valid)
        printf("[AD8232] HR=%d bpm, RR=%d ms, RMSSD=%d ms, pNN50=%d%%\r\n",
               hrv_result.heart_rate_bpm, hrv_result.rr_mean_ms,
               hrv_result.rmssd_ms, hrv_result.pnn50_pct);
    else
        printf("[AD8232] HRV: Calculating...\r\n");
}
