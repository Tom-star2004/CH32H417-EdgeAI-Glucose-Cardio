/*
 * max30102.h — MAX30102 心率血氧传感器 BSP 驱动头文件
 * 目标MCU：沁恒 CH32H417
 * 依赖：bsp_soft_iic.h（通用软件IIC驱动），不直接操作硬件寄存器
 *
 * MAX30102 固定 7 位 IIC 地址：0x57（禁止修改）
 * MAX30102 固定 PART ID   ：0x15（禁止修改）
 */

#ifndef __MAX30102_H
#define __MAX30102_H

#include <stdint.h>
#include "bsp_soft_iic.h"

/* =====================================================================
 * MAX30102 IIC 器件地址（7位格式，符合 IIC v2.1 规范）
 * 7位地址 0x57 → 写地址 0xAE，读地址 0xAF
 * 此地址为 MAX30102 硬件固定值，禁止修改
 * ===================================================================== */
#define MAX30102_DEV_ADDR           0x57U   /* MAX30102 固定 7 位器件地址 */

/* =====================================================================
 * MAX30102 寄存器地址完整定义
 * ===================================================================== */
#define MAX30102_REG_INT_STS1       0x00U   /* 中断状态寄存器 1（只读，读后自动清除） */
#define MAX30102_REG_INT_STS2       0x01U   /* 中断状态寄存器 2 */
#define MAX30102_REG_INT_EN1        0x02U   /* 中断使能寄存器 1 */
#define MAX30102_REG_INT_EN2        0x03U   /* 中断使能寄存器 2 */
#define MAX30102_REG_FIFO_WR_PTR    0x04U   /* FIFO 写指针（当前写入位置） */
#define MAX30102_REG_OVF_COUNTER    0x05U   /* FIFO 溢出计数器 */
#define MAX30102_REG_FIFO_RD_PTR    0x06U   /* FIFO 读指针（当前读取位置） */
#define MAX30102_REG_FIFO_DATA      0x07U   /* FIFO 数据寄存器（读此地址获取采样值） */
#define MAX30102_REG_FIFO_CFG       0x08U   /* FIFO 配置：采样平均、滚动使能、几乎满阈值 */
#define MAX30102_REG_MODE_CFG       0x09U   /* 模式配置：Shutdown、Reset、工作模式 */
#define MAX30102_REG_SPO2_CFG       0x0AU   /* SpO2 配置：ADC 量程、采样率、脉冲宽度 */
#define MAX30102_REG_LED1_PA        0x0CU   /* LED1（红光 RED）驱动电流，1LSB=0.2mA */
#define MAX30102_REG_LED2_PA        0x0DU   /* LED2（红外 IR）驱动电流，1LSB=0.2mA */
#define MAX30102_REG_PILOT_PA       0x10U   /* Pilot LED（接近检测）驱动电流 */
#define MAX30102_REG_MULTI_LED1     0x11U   /* 多 LED 模式槽配置 1（Slot1/Slot2） */
#define MAX30102_REG_MULTI_LED2     0x12U   /* 多 LED 模式槽配置 2（Slot3/Slot4） */
#define MAX30102_REG_TEMP_INT       0x1FU   /* 温度整数部分（有符号，单位 °C） */
#define MAX30102_REG_TEMP_FRAC      0x20U   /* 温度小数部分（0~15，步进 0.0625°C） */
#define MAX30102_REG_TEMP_CFG       0x21U   /* 温度配置（写 bit0=1 启动单次采样） */
#define MAX30102_REG_PROX_INT_THRESH 0x30U  /* 接近中断阈值 */
#define MAX30102_REG_REV_ID         0xFEU   /* 版本 ID（只读） */
#define MAX30102_REG_PART_ID        0xFFU   /* 器件 ID（只读，固定值 0x15） */

/* =====================================================================
 * MAX30102 固定校验值与默认配置参数（用户可修改 DEFAULT_ 开头的宏）
 * ===================================================================== */
#define MAX30102_PART_ID_EXPECTED   0x15U   /* PART_ID 固定值，禁止修改 */

/* 默认 LED 电流配置（1LSB = 0.2mA） */
#define MAX30102_DEFAULT_LED1_PA    0x24U   /* RED  LED 电流约 7.2mA */
#define MAX30102_DEFAULT_LED2_PA    0x24U   /* IR   LED 电流约 7.2mA */
#define MAX30102_DEFAULT_PILOT_PA   0x7FU   /* Pilot LED 电流约 25.4mA */

/* 默认 FIFO 配置：采样平均=1，rollover 开启(bit4=1)，almost full=15 样本
 * 0x1F = 0b00011111: SMP_AVE=1x, FIFO_ROLLOVER_EN=1, FIFO_A_FULL=15
 * rollover 必须开启：否则调度器等待期间 FIFO 溢出后 WR==RD，被误判为空死锁 */
#define MAX30102_DEFAULT_FIFO_CFG   0x1FU

/* 默认 SpO2 配置：ADC 量程=4096nA，采样率=100Hz，脉宽=400us（18bit） */
#define MAX30102_DEFAULT_SPO2_CFG   0x27U

/* 默认中断使能：A_FULL（FIFO 将满）+ PPG_RDY（新数据就绪） */
#define MAX30102_DEFAULT_INT_EN1    0xC0U

/* FIFO 中单次读取的最大样本数（FIFO 深度 32，读缓冲区须不小于此值） */
#define MAX30102_FIFO_DEPTH         32U

/* 软件复位等待超时计数 */
#define MAX30102_RESET_TIMEOUT      100000U

/* =====================================================================
 * 错误码枚举（统一返回 uint8_t，0=成功，非0=错误码）
 * ===================================================================== */
typedef enum
{
    MAX30102_OK             = 0x00U,  /* 操作成功 */
    MAX30102_ERR_IIC        = 0x01U,  /* IIC 通讯失败（器件无响应） */
    MAX30102_ERR_ID         = 0x02U,  /* PART_ID 校验失败（器件不是 MAX30102 或未连接） */
    MAX30102_ERR_RESET      = 0x03U,  /* 软件复位超时 */
    MAX30102_ERR_CFG        = 0x04U,  /* 寄存器配置失败 */
    MAX30102_ERR_FIFO_EMPTY = 0x05U,  /* FIFO 无新数据（WR_PTR == RD_PTR） */
    MAX30102_ERR_PARAM      = 0x06U,  /* 入参非法（空指针或越界） */
    MAX30102_ERR_NOT_READY  = 0x07U,  /* 算法尚未完成首次计算，光学参数还不可用 */
} MAX30102_ErrCode_t;

/* =====================================================================
 * 工作模式枚举
 * ===================================================================== */
typedef enum
{
    MAX30102_MODE_HEART_RATE = 0x02U,   /* 心率模式（仅 RED LED） */
    MAX30102_MODE_SPO2       = 0x03U,   /* 血氧模式（RED + IR LED） */
    MAX30102_MODE_MULTI_LED  = 0x07U,   /* 多 LED 模式（自定义 LED 槽） */
} MAX30102_WorkMode_t;

/* =====================================================================
 * LED 编号枚举
 * ===================================================================== */
typedef enum
{
    MAX30102_LED1 = 1U,   /* LED1：红光 RED */
    MAX30102_LED2 = 2U,   /* LED2：红外 IR  */
} MAX30102_LED_t;

/* =====================================================================
 * 函数声明
 * ===================================================================== */

/* 比赛稳定版参数：缩短首包和滑窗时长，优先保障 10~15s 内出首个稳定结果 */
/**
 * @brief  MAX30102 完整初始化
 * @note   执行顺序：IIC 初始化 → 器件 ID 校验 → 软件复位 → 默认配置（SpO2 双 LED 模式）
 *         默认配置：SpO2 模式，100Hz，LED 约 7mA，可直接上电使用
 * @return MAX30102_OK 成功
 *         MAX30102_ERR_IIC   IIC 通讯失败（检查接线和上拉电阻）
 *         MAX30102_ERR_ID    器件 ID 错误（检查模块型号）
 *         MAX30102_ERR_RESET 复位超时
 *         MAX30102_ERR_CFG   寄存器写入失败
 */
uint8_t bsp_max30102_init(void);

/**
 * @brief  校验器件 PART_ID
 * @note   读取寄存器 0xFF，固定值必须为 0x15
 * @return MAX30102_OK：ID 正确
 *         MAX30102_ERR_ID：ID 不匹配
 *         MAX30102_ERR_IIC：通讯失败
 */
uint8_t bsp_max30102_check_id(void);

/**
 * @brief  执行器件软件复位
 * @note   写 MODE_CFG[bit6]=1 触发，自动等待复位完成（bit6 清零）
 *         复位后恢复出厂默认配置（Shutdown 状态）
 * @return MAX30102_OK 或 MAX30102_ERR_RESET（等待超时）
 */
uint8_t bsp_max30102_reset(void);

/**
 * @brief  配置工作模式
 * @param  mode  目标工作模式（见 MAX30102_WorkMode_t）
 * @return MAX30102_OK 或 MAX30102_ERR_IIC
 */
uint8_t bsp_max30102_set_mode(MAX30102_WorkMode_t mode);

/**
 * @brief  配置 LED 驱动电流
 * @param  led     LED 编号（MAX30102_LED1 或 MAX30102_LED2）
 * @param  pa_val  电流寄存器值（0x00~0xFF，1LSB=0.2mA，0xFF≈50.8mA）
 * @return MAX30102_OK 或错误码
 */
uint8_t bsp_max30102_set_led_current(MAX30102_LED_t led, uint8_t pa_val);

/**
 * @brief  配置 FIFO 参数
 * @param  fifo_cfg  FIFO 配置寄存器值
 *                   bits[7:5]=SMP_AVE（采样平均），bit[4]=FIFO_ROLLOVER_EN，bits[3:0]=FIFO_A_FULL
 * @return MAX30102_OK 或 MAX30102_ERR_IIC
 */
uint8_t bsp_max30102_config_fifo(uint8_t fifo_cfg);

/**
 * @brief  读取 FIFO 中的有效采样数据
 * @note   先通过 WR_PTR 和 RD_PTR 计算有效样本数，再按需批量读取，避免读空
 *         每个样本 = 6 字节（RED 3字节 + IR 3字节），数据高 18bit 有效
 * @param  p_red_buf  RED 通道采样值缓冲区（18bit），不可为 NULL，须 >= MAX30102_FIFO_DEPTH
 * @param  p_ir_buf   IR  通道采样值缓冲区（18bit），不可为 NULL，须 >= MAX30102_FIFO_DEPTH
 * @param  p_count    实际读出的样本数，不可为 NULL
 * @return MAX30102_OK：读取成功
 *         MAX30102_ERR_FIFO_EMPTY：FIFO 无新数据
 *         MAX30102_ERR_PARAM：空指针
 *         MAX30102_ERR_IIC：通讯失败
 */
uint8_t bsp_max30102_read_fifo(uint32_t *p_red_buf, uint32_t *p_ir_buf, uint8_t *p_count);

/**
 * @brief  读取内置温度传感器
 * @note   温度（°C）= p_temp_int + p_temp_frac × 0.0625
 *         需先启动温度采样（写 TEMP_CFG bit0=1），等待约 29ms 后读取
 * @param  p_temp_int   整数部分（有符号，-40~85°C 范围），不可为 NULL
 * @param  p_temp_frac  小数部分（0~15），不可为 NULL
 * @return MAX30102_OK 或错误码
 */
uint8_t bsp_max30102_read_temperature(int8_t *p_temp_int, uint8_t *p_temp_frac);

/**
 * @brief  器件关机（进入低功耗 Shutdown 模式）
 * @note   写 MODE_CFG[bit7]=1，LED 停止工作，电流降至 ~0.7μA
 * @return MAX30102_OK 或 MAX30102_ERR_IIC
 */
uint8_t bsp_max30102_shutdown(void);

/**
 * @brief  器件唤醒（退出 Shutdown 模式）
 * @note   写 MODE_CFG[bit7]=0，恢复上次配置的工作模式
 * @return MAX30102_OK 或 MAX30102_ERR_IIC
 */
uint8_t bsp_max30102_wakeup(void);

/* =====================================================================
 * HR / SpO2 算法相关宏（Maxim 官方算法参数）
 * ===================================================================== */
#define MAX30102_ALGO_BUFFER_SIZE   500U   /* 算法输入样本数（100Hz × 5s） */
#define MAX30102_ALGO_FS            100U   /* 采样率 Hz */
#define MAX30102_ALGO_MA4_SIZE      4U     /* 4 阶移动平均窗口 */
#define MAX30102_ALGO_SLIDE         200U   /* 每次滑动丢弃/补充样本数（2s 更新一次） */
#define MAX30102_ALGO_SMOOTH_N      5U     /* HR 输出中值滤波窗口（5个有效值取中值） */

/**
 * @brief  采集 500 个样本后计算心率和血氧
 * @note   首次调用会阻塞约 5s（采集缓冲区）；后续调用丢弃旧 200 个补充新 200 个（约 2s）
 *         HR 输出经过 5 点中值滤波，结果更稳定
 *         须在 MAX30102 完整初始化后调用
 * @param  p_hr         心率输出（bpm），仅 *p_hr_valid=1 时有效
 * @param  p_hr_valid   心率有效标志：1=有效，0=无效（信号质量差）
 * @param  p_spo2       血氧输出（%），仅 *p_spo2_valid=1 时有效
 * @param  p_spo2_valid 血氧有效标志：1=有效，0=无效
 * @return MAX30102_OK 或 MAX30102_ERR_IIC（采集过程通讯失败）
 */
uint8_t bsp_max30102_get_hr_spo2(int32_t *p_hr,   int8_t *p_hr_valid,
                                  int32_t *p_spo2, int8_t *p_spo2_valid);

typedef struct
{
    float r_red_ir;
    float pi_red_percent;
    float pi_ir_percent;
    float upstroke_ms;
} max30102_capture_features_t;

/**
 * @brief  获取最近一次算法运算后的原始光学参数
 * @note   必须在 bsp_max30102_get_hr_spo2() 完成首次计算后才有效
 *         供 glucose_nir 模块使用，上层业务代码不应直接调用此函数
 *
 * @param  pi_percent  IR 灌注指数 PI = RMS(AC_IR) / DC_IR × 100  (%)
 *                     反映末梢血管充盈程度，正常 1~5%，糖尿病患者偏低
 * @param  r_ratio     光学比值 R = (AC_Red/DC_Red) / (AC_IR/DC_IR)
 *                     与 SpO2 强相关（SpO2 = 110 - 25×R），正常约 0.4~0.6
 * @return MAX30102_OK          参数有效
 *         MAX30102_ERR_NOT_READY  算法尚未运行，参数无效
 *         MAX30102_ERR_PARAM   空指针
 */
uint8_t bsp_max30102_get_optical_params(float *pi_percent, float *r_ratio);
uint8_t bsp_max30102_get_capture_features(max30102_capture_features_t *features);

/* 比赛稳定版参数：缩短首包和滑窗时长，优先保障 10~15s 内出首个稳定结果 */
#undef MAX30102_ALGO_BUFFER_SIZE
#undef MAX30102_ALGO_SLIDE
#undef MAX30102_ALGO_SMOOTH_N
#define MAX30102_ALGO_BUFFER_SIZE   320U
#define MAX30102_ALGO_SLIDE         100U
#define MAX30102_ALGO_SMOOTH_N      3U

#endif /* __MAX30102_H */
