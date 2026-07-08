/*
 * max30102.c — MAX30102 心率血氧传感器 BSP 驱动实现
 * 目标MCU：沁恒 CH32H417
 * 依赖：bsp_soft_iic（通用软件IIC驱动），不直接操作任何硬件寄存器
 *
 * 所有寄存器读写均通过 bsp_soft_iic_read_reg / bsp_soft_iic_write_reg 完成，
 * 更换 IIC 驱动（如切换为硬件IIC）时只需替换 bsp_soft_iic 接口，本文件无需修改。
 */

#include "max30102.h"
#include "debug.h"   /* Delay_Ms() */
#include <stdio.h>

#ifndef MAX30102_LOG_ENABLE
#define MAX30102_LOG_ENABLE 0U
#endif

#if MAX30102_LOG_ENABLE
#define MAX30102_LOG(...) printf(__VA_ARGS__)
#else
#define MAX30102_LOG(...) do { } while (0)
#endif

#define MAX30102_ERR_LOG(...) printf(__VA_ARGS__)

static void max30102_runtime_reset(void);
__attribute__((weak)) void app_background_service(void);
__attribute__((weak)) void app_display_service(void);

void app_background_service(void)
{
}

void app_display_service(void)
{
    app_background_service();
}

static void max30102_idle_delay_ms(uint32_t delay_ms)
{
    uint32_t i;

    for (i = 0U; i < delay_ms; i++)
    {
        app_display_service();
        if ((i % 5U) == 0U)
        {
            app_background_service();
        }
        Delay_Ms(1);
    }
}

/* =====================================================================
 * 内部辅助函数：读/写寄存器的简化封装
 * ===================================================================== */

/**
 * @brief  读单字节寄存器（内部使用），失败自动打印错误信息
 * @param  reg     寄存器地址
 * @param  p_val   读取结果指针
 * @return MAX30102_OK 或 MAX30102_ERR_IIC
 */
static uint8_t max30102_read(uint8_t reg, uint8_t *p_val)
{
    uint8_t ret;

    if (p_val == NULL)
        return MAX30102_ERR_PARAM;

    ret = bsp_soft_iic_read_reg(MAX30102_DEV_ADDR, reg, p_val);
    if (ret != BSP_IIC_OK)
    {
        MAX30102_ERR_LOG("[MAX30102] IIC read reg 0x%02X failed, err=%d\r\n", reg, ret);
        return MAX30102_ERR_IIC;
    }
    return MAX30102_OK;
}

/**
 * @brief  写单字节寄存器（内部使用），失败自动打印错误信息
 * @param  reg   寄存器地址
 * @param  val   写入数据
 * @return MAX30102_OK 或 MAX30102_ERR_IIC
 */
static uint8_t max30102_write(uint8_t reg, uint8_t val)
{
    uint8_t ret;

    ret = bsp_soft_iic_write_reg(MAX30102_DEV_ADDR, reg, val);
    if (ret != BSP_IIC_OK)
    {
        MAX30102_ERR_LOG("[MAX30102] IIC write reg 0x%02X failed, err=%d\r\n", reg, ret);
        return MAX30102_ERR_IIC;
    }
    return MAX30102_OK;
}

/* =====================================================================
 * PART_ID 校验
 * ===================================================================== */

/**
 * @brief  校验 PART_ID 寄存器（0xFF），确认器件是否为 MAX30102
 * @note   MAX30102 固定 PART_ID = 0x15，非此值说明器件不匹配或通信异常
 * @return MAX30102_OK、MAX30102_ERR_ID 或 MAX30102_ERR_IIC
 */
uint8_t bsp_max30102_check_id(void)
{
    uint8_t id  = 0;
    uint8_t ret;

    ret = max30102_read(MAX30102_REG_PART_ID, &id);
    if (ret != MAX30102_OK)
        return MAX30102_ERR_IIC;

    MAX30102_LOG("[MAX30102] PART_ID = 0x%02X (expected: 0x%02X)\r\n",
                 id, MAX30102_PART_ID_EXPECTED);

    if (id != MAX30102_PART_ID_EXPECTED)
    {
        MAX30102_ERR_LOG("[MAX30102] ERROR: PART_ID mismatch! Device not connected or wrong model\r\n");
        return MAX30102_ERR_ID;
    }

    MAX30102_LOG("[MAX30102] PART_ID OK\r\n");
    return MAX30102_OK;
}

/* =====================================================================
 * 软件复位
 * ===================================================================== */

/**
 * @brief  执行 MAX30102 软件复位
 * @note   写 MODE_CFG[bit6]=1，硬件自动将 bit6 清零表示复位完成
 *         复位后器件进入 Shutdown 状态，需重新配置工作参数
 * @return MAX30102_OK 或 MAX30102_ERR_RESET（等待超时）
 */
uint8_t bsp_max30102_reset(void)
{
    uint8_t  reg_val = 0;
    uint32_t timeout = MAX30102_RESET_TIMEOUT;
    uint8_t  ret;

    /* 写 bit6=1 触发软件复位 */
    ret = max30102_write(MAX30102_REG_MODE_CFG, 0x40U);
    if (ret != MAX30102_OK)
        return MAX30102_ERR_IIC;

    /* 等待复位完成（bit6 自动被硬件清零） */
    do
    {
        Delay_Ms(1);
        ret = max30102_read(MAX30102_REG_MODE_CFG, &reg_val);
        if (ret != MAX30102_OK)
            return MAX30102_ERR_IIC;

        if (--timeout == 0)
        {
            MAX30102_ERR_LOG("[MAX30102] Software reset timeout!\r\n");
            return MAX30102_ERR_RESET;
        }
    }
    while (reg_val & 0x40U);   /* bit6 为 1 表示复位仍在进行 */

    MAX30102_LOG("[MAX30102] Software reset done\r\n");
    return MAX30102_OK;
}

/* =====================================================================
 * 工作模式设置
 * ===================================================================== */

/**
 * @brief  设置 MAX30102 工作模式
 * @note   仅修改 MODE_CFG 的低 3 位，保留 Shutdown 和 Reset 控制位
 * @param  mode  目标工作模式
 * @return MAX30102_OK 或错误码
 */
uint8_t bsp_max30102_set_mode(MAX30102_WorkMode_t mode)
{
    uint8_t reg_val = 0;
    uint8_t ret;

    /* 先读出当前值，仅修改低 3 位，保留其他位 */
    ret = max30102_read(MAX30102_REG_MODE_CFG, &reg_val);
    if (ret != MAX30102_OK) return ret;

    reg_val = (uint8_t)((reg_val & 0xF8U) | ((uint8_t)mode & 0x07U));

    ret = max30102_write(MAX30102_REG_MODE_CFG, reg_val);
    if (ret != MAX30102_OK) return ret;

    MAX30102_LOG("[MAX30102] Mode set: 0x%02X\r\n", (uint8_t)mode);
    return MAX30102_OK;
}

/* =====================================================================
 * LED 电流配置
 * ===================================================================== */

/**
 * @brief  设置指定 LED 的驱动电流
 * @param  led     LED 编号（MAX30102_LED1=RED，MAX30102_LED2=IR）
 * @param  pa_val  电流寄存器值（0x00~0xFF，1LSB=0.2mA）
 * @return MAX30102_OK 或错误码
 */
uint8_t bsp_max30102_set_led_current(MAX30102_LED_t led, uint8_t pa_val)
{
    uint8_t reg;
    uint8_t ret;

    /* 参数合法性检查 */
    if (led != MAX30102_LED1 && led != MAX30102_LED2)
        return MAX30102_ERR_PARAM;

    reg = (led == MAX30102_LED1) ? MAX30102_REG_LED1_PA : MAX30102_REG_LED2_PA;

    ret = max30102_write(reg, pa_val);
    if (ret != MAX30102_OK) return ret;

    MAX30102_LOG("[MAX30102] LED%d current reg=0x%02X (~%.1f mA)\r\n",
                 (int)led, pa_val, (float)pa_val * 0.2f);

    return MAX30102_OK;
}

/* =====================================================================
 * FIFO 配置
 * ===================================================================== */

/**
 * @brief  配置 FIFO 参数
 * @param  fifo_cfg  FIFO 配置字节值
 * @return MAX30102_OK 或 MAX30102_ERR_IIC
 */
uint8_t bsp_max30102_config_fifo(uint8_t fifo_cfg)
{
    return (max30102_write(MAX30102_REG_FIFO_CFG, fifo_cfg) == MAX30102_OK)
           ? MAX30102_OK : MAX30102_ERR_CFG;
}

/* =====================================================================
 * FIFO 数据读取
 * ===================================================================== */

/**
 * @brief  读取 FIFO 中所有待读样本（自动计算有效样本数）
 * @note   FIFO 中每个样本占 6 字节：
 *           字节 0~2: RED 数据（高 18bit 有效，低 6bit 为 0）
 *           字节 3~5: IR  数据（高 18bit 有效，低 6bit 为 0）
 * @param  p_red_buf  RED 通道缓冲区
 * @param  p_ir_buf   IR  通道缓冲区
 * @param  p_count    实际读出样本数
 * @return MAX30102_OK 或错误码
 */
uint8_t bsp_max30102_read_fifo(uint32_t *p_red_buf, uint32_t *p_ir_buf, uint8_t *p_count)
{
    uint8_t  wr_ptr   = 0;
    uint8_t  rd_ptr   = 0;
    uint8_t  num_samples;
    uint8_t  raw[6];
    uint8_t  i;
    uint8_t  ret;

    /* 入参非空检查 */
    if (p_red_buf == NULL || p_ir_buf == NULL || p_count == NULL)
        return MAX30102_ERR_PARAM;

    *p_count = 0;

    /* 读取 FIFO 写指针和读指针 */
    ret = max30102_read(MAX30102_REG_FIFO_WR_PTR, &wr_ptr);
    if (ret != MAX30102_OK) return MAX30102_ERR_IIC;

    ret = max30102_read(MAX30102_REG_FIFO_RD_PTR, &rd_ptr);
    if (ret != MAX30102_OK) return MAX30102_ERR_IIC;

    wr_ptr &= 0x1FU;
    rd_ptr &= 0x1FU;

    /* 计算 FIFO 中有效样本数（循环缓冲区，取模 32） */
    if (wr_ptr >= rd_ptr)
        num_samples = (uint8_t)(wr_ptr - rd_ptr);
    else
        num_samples = (uint8_t)(32U - rd_ptr + wr_ptr);

    /* FIFO 空检测 */
    if (num_samples == 0)
        return MAX30102_ERR_FIFO_EMPTY;

    /* 限制读取数量，防止缓冲区溢出 */
    if (num_samples > MAX30102_FIFO_DEPTH)
        num_samples = MAX30102_FIFO_DEPTH;

    /* 批量读取 FIFO 数据 */
    for (i = 0; i < num_samples; i++)
    {
        /* 连续读取 6 字节（RED 3字节 + IR 3字节） */
        ret = bsp_soft_iic_read_regs(MAX30102_DEV_ADDR,
                                     MAX30102_REG_FIFO_DATA,
                                     raw, 6U);
        if (ret != BSP_IIC_OK)
            return MAX30102_ERR_IIC;

        /* 解析 RED 数据（字节0~2，高18bit有效） */
        p_red_buf[i]  = ((uint32_t)raw[0] << 16U)
                      | ((uint32_t)raw[1] <<  8U)
                      |  (uint32_t)raw[2];
        p_red_buf[i] &= 0x0003FFFFUL;  /* 保留低 18bit */

        /* 解析 IR 数据（字节3~5，高18bit有效） */
        p_ir_buf[i]   = ((uint32_t)raw[3] << 16U)
                      | ((uint32_t)raw[4] <<  8U)
                      |  (uint32_t)raw[5];
        p_ir_buf[i]  &= 0x0003FFFFUL;  /* 保留低 18bit */
    }

    *p_count = num_samples;

    return MAX30102_OK;
}

/* =====================================================================
 * 温度传感器读取
 * ===================================================================== */

/**
 * @brief  读取内置温度传感器
 * @note   先启动单次采样（写 TEMP_CFG bit0=1），等待约 29ms，再读整数和小数部分
 *         温度（°C）= *p_temp_int + *p_temp_frac × 0.0625
 * @param  p_temp_int   温度整数部分（有符号），范围 -40~85
 * @param  p_temp_frac  温度小数部分（0~15）
 * @return MAX30102_OK 或错误码
 */
uint8_t bsp_max30102_read_temperature(int8_t *p_temp_int, uint8_t *p_temp_frac)
{
    uint8_t  raw_int  = 0;
    uint8_t  raw_frac = 0;
    uint8_t  ret;

    /* 入参非空检查 */
    if (p_temp_int == NULL || p_temp_frac == NULL)
        return MAX30102_ERR_PARAM;

    /* 启动单次温度采样（bit0=1） */
    ret = max30102_write(MAX30102_REG_TEMP_CFG, 0x01U);
    if (ret != MAX30102_OK) return ret;

    /* 等待采样完成（约 29ms） */
    Delay_Ms(30);

    /* 读取整数部分 */
    ret = max30102_read(MAX30102_REG_TEMP_INT, &raw_int);
    if (ret != MAX30102_OK) return ret;

    /* 读取小数部分 */
    ret = max30102_read(MAX30102_REG_TEMP_FRAC, &raw_frac);
    if (ret != MAX30102_OK) return ret;

    /* 整数部分为有符号数（二补码） */
    *p_temp_int  = (int8_t)raw_int;
    *p_temp_frac = (uint8_t)(raw_frac & 0x0FU);  /* 低 4bit 有效 */

    return MAX30102_OK;
}

/* =====================================================================
 * 低功耗控制
 * ===================================================================== */

/**
 * @brief  进入 Shutdown 低功耗模式（LED 停止工作）
 * @note   写 MODE_CFG[bit7]=1，静态电流降至约 0.7μA
 * @return MAX30102_OK 或 MAX30102_ERR_IIC
 */
uint8_t bsp_max30102_shutdown(void)
{
    uint8_t reg_val = 0;
    uint8_t ret;

    ret = max30102_read(MAX30102_REG_MODE_CFG, &reg_val);
    if (ret != MAX30102_OK) return ret;

    reg_val |= 0x80U;   /* 置位 bit7 = Shutdown */

    ret = max30102_write(MAX30102_REG_MODE_CFG, reg_val);
    if (ret != MAX30102_OK) return ret;

    MAX30102_LOG("[MAX30102] Shutdown (low power)\r\n");
    return MAX30102_OK;
}

/**
 * @brief  退出 Shutdown 模式（唤醒器件）
 * @note   写 MODE_CFG[bit7]=0，器件恢复工作
 * @return MAX30102_OK 或 MAX30102_ERR_IIC
 */
uint8_t bsp_max30102_wakeup(void)
{
    uint8_t reg_val = 0;
    uint8_t ret;

    ret = max30102_read(MAX30102_REG_MODE_CFG, &reg_val);
    if (ret != MAX30102_OK) return ret;

    reg_val &= (uint8_t)(~0x80U);   /* 清除 bit7 = 退出 Shutdown */

    ret = max30102_write(MAX30102_REG_MODE_CFG, reg_val);
    if (ret != MAX30102_OK) return ret;

    MAX30102_LOG("[MAX30102] Wakeup OK\r\n");
    return MAX30102_OK;
}

/* =====================================================================
 * MAX30102 完整初始化
 * ===================================================================== */

/**
 * @brief  MAX30102 完整初始化（含 IIC 初始化、ID 校验、复位、默认配置）
 * @note   默认配置：SpO2 双 LED 模式，100Hz，脉宽 400us（18bit ADC），LED 电流约 7mA
 *         返回值携带具体失败阶段，便于快速定位问题：
 *           MAX30102_ERR_IIC  → IIC 通讯异常，检查 PB12/PB13 接线和上拉电阻（4.7kΩ）
 *           MAX30102_ERR_ID   → 器件未响应或型号不对
 *           MAX30102_ERR_RESET→ 复位超时（极少见）
 *           MAX30102_ERR_CFG  → 寄存器写入失败
 * @return MAX30102_OK 或错误码
 */
uint8_t bsp_max30102_init(void)
{
    uint8_t ret;
    uint8_t dummy = 0;

    max30102_runtime_reset();

    /* 步骤1：初始化软件 IIC 总线（PB12=SCL，PB13=SDA） */
    bsp_soft_iic_init();
    Delay_Ms(10);   /* 等待电源稳定 */
    MAX30102_LOG("[MAX30102] Step1: Soft IIC init OK (PB12=SCL, PB13=SDA)\r\n");

    /* 步骤2：校验器件 PART_ID */
    ret = bsp_max30102_check_id();
    if (ret != MAX30102_OK)
    {
        MAX30102_ERR_LOG("[MAX30102] Step2 FAIL: ID check failed, err=%d\r\n", ret);
        return ret;
    }
    MAX30102_LOG("[MAX30102] Step2: ID check OK\r\n");

    /* 步骤3：软件复位，恢复默认寄存器状态 */
    ret = bsp_max30102_reset();
    if (ret != MAX30102_OK)
    {
        MAX30102_ERR_LOG("[MAX30102] Step3 FAIL: reset error, err=%d\r\n", ret);
        return ret;
    }
    MAX30102_LOG("[MAX30102] Step3: Reset OK\r\n");

    /* 步骤4：清除初始中断状态（读清除） */
    max30102_read(MAX30102_REG_INT_STS1, &dummy);
    max30102_read(MAX30102_REG_INT_STS2, &dummy);

    /* 步骤5：配置 FIFO */
    if (max30102_write(MAX30102_REG_INT_EN1,  MAX30102_DEFAULT_INT_EN1) != MAX30102_OK ||
        max30102_write(MAX30102_REG_INT_EN2,  0x00U)                    != MAX30102_OK ||
        max30102_write(MAX30102_REG_FIFO_WR_PTR, 0x00U)                 != MAX30102_OK ||
        max30102_write(MAX30102_REG_OVF_COUNTER, 0x00U)                 != MAX30102_OK ||
        max30102_write(MAX30102_REG_FIFO_RD_PTR, 0x00U)                 != MAX30102_OK ||
        max30102_write(MAX30102_REG_FIFO_CFG, MAX30102_DEFAULT_FIFO_CFG)!= MAX30102_OK)
    {
        MAX30102_ERR_LOG("[MAX30102] Step5 FAIL: FIFO config error\r\n");
        return MAX30102_ERR_CFG;
    }

    /* 步骤6：设置工作模式为 SpO2（RED + IR 双 LED） */
    if (max30102_write(MAX30102_REG_MODE_CFG, (uint8_t)MAX30102_MODE_SPO2) != MAX30102_OK)
    {
        MAX30102_ERR_LOG("[MAX30102] Step6 FAIL: mode config error\r\n");
        return MAX30102_ERR_CFG;
    }

    /* 步骤7：配置 SpO2 参数（ADC 量程、采样率、脉宽） */
    if (max30102_write(MAX30102_REG_SPO2_CFG,  MAX30102_DEFAULT_SPO2_CFG) != MAX30102_OK ||
        max30102_write(MAX30102_REG_LED1_PA,   MAX30102_DEFAULT_LED1_PA)   != MAX30102_OK ||
        max30102_write(MAX30102_REG_LED2_PA,   MAX30102_DEFAULT_LED2_PA)   != MAX30102_OK ||
        max30102_write(MAX30102_REG_PILOT_PA,  MAX30102_DEFAULT_PILOT_PA)  != MAX30102_OK)
    {
        MAX30102_ERR_LOG("[MAX30102] Step7 FAIL: LED config error\r\n");
        return MAX30102_ERR_CFG;
    }

    MAX30102_LOG("[MAX30102] Init OK! SpO2 mode, 100Hz, LED ~7mA\r\n");
    return MAX30102_OK;
}

/* =====================================================================
 * HR / SpO2 Algorithm  (based on Maxim Integrated official algorithm)
 * All buffer management is internal — upper layer calls one function only.
 * ===================================================================== */

/* SpO2 lookup table: index = ratio*10 (0..183), value = SpO2% */
static const uint8_t uch_spo2_table[184] = {
    95, 95, 95, 96, 96, 96, 97, 97, 97, 97,
    97, 98, 98, 98, 98, 98, 99, 99, 99, 99,
    99, 99, 99, 99, 100,100,100,100,100,100,
    100,100,100,100,100,100,100,100,100,100,
    100,100,100,100, 99, 99, 99, 99, 99, 99,
     99, 99, 98, 98, 98, 98, 98, 98, 97, 97,
     97, 97, 96, 96, 96, 96, 95, 95, 95, 95,
     94, 94, 94, 93, 93, 93, 92, 92, 92, 91,
     91, 90, 90, 89, 89, 89, 88, 88, 87, 87,
     86, 86, 85, 85, 84, 84, 83, 82, 82, 81,
     81, 80, 80, 79, 78, 78, 77, 76, 76, 75,
     74, 74, 73, 72, 72, 71, 70, 69, 69, 68,
     67, 66, 66, 65, 64, 63, 62, 62, 61, 60,
     59, 58, 57, 56, 56, 55, 54, 53, 52, 51,
     50, 49, 48, 47, 46, 45, 44, 43, 42, 41,
     40, 39, 38, 37, 36, 35, 34, 33, 31, 30,
     29, 28, 27, 25, 24, 23, 22, 20, 19, 18,
     16, 15, 13, 12, 10,  9,  7,  6,  4,  3,
      1,  0,  0,  0
};

/* Hamming window coefficients (5-point, scaled x1024) */
static const uint16_t auw_hamm[5] = { 41, 276, 512, 276, 41 };

/* Internal sample ring buffer */
#define ALGO_BUF  MAX30102_ALGO_BUFFER_SIZE  /* 500 */

static uint32_t s_red_buf[ALGO_BUF];
static uint32_t s_ir_buf[ALGO_BUF];

/* 光学参数缓存（算法每次运行后更新），供 glucose_nir 模块读取 */
static float   s_last_pi      = 0.0f;   /* IR 灌注指数 (%) */
static float   s_last_pi_red  = 0.0f;   /* RED 灌注指数 (%) */
static float   s_last_r_ratio = 0.0f;   /* Red/IR 光学比值 R */
static float   s_last_upstroke_ms = 0.0f;
static uint8_t s_optical_ready = 0U;    /* 1=参数有效 */
static uint8_t s_optical_seed_count = 0U;
static uint8_t  s_buf_filled = 0;   /* 1 = first 500 samples already collected */

#define MAX30102_OPTICAL_PI_CLIP_MAX      40.0f
#define MAX30102_OPTICAL_PI_PLAUSIBLE_MAX 12.0f
#define MAX30102_OPTICAL_R_PLAUSIBLE_MIN  0.25f
#define MAX30102_OPTICAL_R_PLAUSIBLE_MAX  1.40f
#define MAX30102_OPTICAL_WARMUP_SAMPLES   2U

/* Working arrays for algorithm (static to avoid stack overflow) */
static int32_t  an_x[ALGO_BUF];        /* IR after DC removal */
static int32_t  an_y[ALGO_BUF];        /* RED after DC removal */
static int32_t  an_dx[ALGO_BUF - 4U];  /* derivative + MA result */

/* HR 算法检测到的心拍峰位置（an_dx 域），供 upstroke 复用 */
#define UPSTROKE_HR_PEAK_MAX  20
static int32_t  s_hr_peaks[UPSTROKE_HR_PEAK_MAX];
static int32_t  s_hr_peak_cnt = 0;

static void max30102_runtime_reset(void)
{
    s_last_pi = 0.0f;
    s_last_pi_red = 0.0f;
    s_last_r_ratio = 0.0f;
    s_last_upstroke_ms = 0.0f;
    s_optical_ready = 0U;
    s_optical_seed_count = 0U;
    s_buf_filled = 0U;
    s_hr_peak_cnt = 0;
}

static int32_t max30102_abs_i32(int32_t v)
{
    return (v >= 0) ? v : -v;
}

static uint32_t max30102_isqrt_u64(uint64_t v)
{
    uint64_t x, y;

    if (v == 0U) return 0U;

    x = v;
    y = (x + 1U) >> 1U;
    while (y < x)
    {
        x = y;
        y = (x + v / x) >> 1U;
    }

    return (uint32_t)x;
}

static uint8_t max30102_optical_sample_reasonable(float pi_ir_inst, float pi_red_inst,
                                                  float r_inst, int8_t hr_valid,
                                                  int8_t spo2_valid)
{
    if (!hr_valid || !spo2_valid)
    {
        return 0U;
    }

    if (pi_ir_inst >= (MAX30102_OPTICAL_PI_CLIP_MAX - 0.01f) ||
        pi_red_inst >= (MAX30102_OPTICAL_PI_CLIP_MAX - 0.01f))
    {
        return 0U;
    }

    if (pi_ir_inst > MAX30102_OPTICAL_PI_PLAUSIBLE_MAX ||
        pi_red_inst > MAX30102_OPTICAL_PI_PLAUSIBLE_MAX)
    {
        return 0U;
    }

    if (r_inst < MAX30102_OPTICAL_R_PLAUSIBLE_MIN ||
        r_inst > MAX30102_OPTICAL_R_PLAUSIBLE_MAX)
    {
        return 0U;
    }

    return 1U;
}

/*
 * 基于 HR 算法检测到的心拍峰（an_dx 域）定位 an_x[]（原始 IR）上的
 * 真实 systolic peak 和 diastolic valley，计算每拍 upstroke 时间，
 * 输出多拍中位数。失败返回 0.0f。
 *
 * an_dx[] 峰 ≈ IR 信号最陡上升点。从此锚点：
 *   - 向后搜 an_x[] 找真实 systolic peak（局部最大值）
 *   - 向前搜 an_x[] 找 diastolic valley（局部最小值）
 *   - upstroke = peak_idx - valley_idx
 */
/*
 * 从 HR 峰锚点出发，在 an_x[]（原始 IR DC-removed）上：
 *   1) 向后找 systolic peak（+0~+15 样本）
 *   2) 从锚点往回走，找 diastolic foot：
 *      不找全局最小（会被基线漂移骗到远端），
 *      而是找第一个「拐点」—— 信号不再下降的位置。
 *   3) 多拍取中位数。
 */
static float max30102_calc_upstroke_ms(void)
{
    if (s_hr_peak_cnt < 2) return 0.0f;

    #define UP_MAX_BEATS  8
    float up_arr[UP_MAX_BEATS];
    int32_t up_cnt = 0;
    int32_t i;

    int32_t start = (s_hr_peak_cnt > UP_MAX_BEATS) ? (s_hr_peak_cnt - UP_MAX_BEATS) : 0;

    for (int32_t p = start; p < s_hr_peak_cnt; p++)
    {
        int32_t anchor = s_hr_peaks[p];
        int32_t ax_anchor = anchor + 2;
        if (ax_anchor >= (int32_t)ALGO_BUF) ax_anchor = (int32_t)ALGO_BUF - 1;

        /* --- systolic peak: anchor 后方 0~15 样本 --- */
        int32_t search_end = ax_anchor + 15;
        if (search_end >= (int32_t)ALGO_BUF) search_end = (int32_t)ALGO_BUF - 1;

        int32_t ppg_peak = ax_anchor;
        for (i = ax_anchor; i <= search_end; i++)
        {
            if (an_x[i] > an_x[ppg_peak]) ppg_peak = i;
        }

        /* --- diastolic foot: 从锚点往回走找拐点 --- */
        /* 策略：从 ax_anchor-2 开始回退，用 3 点滑动窗判断：
         *   若 an_x[i] <= an_x[i+1] 且 an_x[i] <= an_x[i-1]  → 局部最小 = foot
         *   或 an_x[i] > an_x[i+1]（信号开始回升）→ foot = i+1
         * 搜索上限 25 样本（250ms），足够覆盖最慢 upstroke */
        int32_t search_back = 25;
        int32_t back_limit = ax_anchor - search_back;
        if (back_limit < 1) back_limit = 1;

        int32_t ppg_valley = -1;

        for (i = ax_anchor - 2; i >= back_limit; i--)
        {
            /* 局部最小值：比左右邻居都低或相等 */
            if (an_x[i] <= an_x[i + 1] && an_x[i] <= an_x[i - 1])
            {
                ppg_valley = i;
                break;
            }
        }

        /* 如果没找到严格局部最小，回退到窄窗口全局最小 */
        if (ppg_valley < 0)
        {
            ppg_valley = ax_anchor - 2;
            for (i = ax_anchor - 2; i >= back_limit; i--)
            {
                if (an_x[i] < an_x[ppg_valley]) ppg_valley = i;
            }
        }

        if (ppg_valley < 0 || ppg_peak <= ppg_valley) continue;

        int32_t amp = an_x[ppg_peak] - an_x[ppg_valley];
        if (amp < 16) continue;

        int32_t samples = ppg_peak - ppg_valley;
        float ms = (float)samples * 1000.0f / (float)MAX30102_ALGO_FS;

        /* 生理范围 50~250ms（正常 upstroke） */
        if (ms >= 50.0f && ms <= 250.0f)
        {
            up_arr[up_cnt++] = ms;
            if (up_cnt >= UP_MAX_BEATS) break;
        }
    }

    if (up_cnt == 0) return 0.0f;

    /* 插入排序取中位数 */
    for (int32_t a = 1; a < up_cnt; a++)
    {
        float tmp = up_arr[a];
        int32_t b = a - 1;
        while (b >= 0 && up_arr[b] > tmp)
        {
            up_arr[b + 1] = up_arr[b];
            b--;
        }
        up_arr[b + 1] = tmp;
    }

    return up_arr[up_cnt / 2];
    #undef UP_MAX_BEATS
}

/* -----------------------------------------------------------------------
 * Internal helper: collect exactly `n` fresh samples into caller's arrays.
 * Returns MAX30102_OK or MAX30102_ERR_IIC.
 * ----------------------------------------------------------------------- */
static uint8_t algo_collect(uint32_t *p_red, uint32_t *p_ir, uint32_t n)
{
    uint32_t collected = 0;
    uint32_t red_tmp[MAX30102_FIFO_DEPTH];
    uint32_t ir_tmp[MAX30102_FIFO_DEPTH];
    uint8_t  cnt;
    uint8_t  ret;
    uint32_t j;

    while (collected < n)
    {
        ret = bsp_max30102_read_fifo(red_tmp, ir_tmp, &cnt);
        if (ret == MAX30102_ERR_IIC)
            return MAX30102_ERR_IIC;

        if (ret == MAX30102_OK && cnt > 0)
        {
            for (j = 0; j < cnt && collected < n; j++, collected++)
            {
                p_red[collected] = red_tmp[j];
                p_ir[collected]  = ir_tmp[j];
            }
        }
        max30102_idle_delay_ms(5U);   /* 轮询等待期间继续服务 UI / 触摸 / 串口 */
    }
    return MAX30102_OK;
}

/* -----------------------------------------------------------------------
 * Internal: find peaks above min_height in an array of length len,
 * store indices into peaks[], return count (max max_peaks).
 * ----------------------------------------------------------------------- */
static int32_t algo_peaks_above_min(const int32_t *p_arr, int32_t len,
                                    int32_t min_height,
                                    int32_t *p_peaks, int32_t max_peaks)
{
    int32_t i, count = 0;
    for (i = 1; i < len - 1; i++)
    {
        if (p_arr[i] > min_height &&
            p_arr[i] > p_arr[i - 1] &&
            p_arr[i] > p_arr[i + 1])
        {
            if (count < max_peaks)
                p_peaks[count++] = i;
        }
    }
    return count;
}

/* -----------------------------------------------------------------------
 * Internal: remove peaks that are closer than min_dist to each other
 * (keep the higher one). Simple O(n^2) approach, n is small (<20).
 * ----------------------------------------------------------------------- */
static int32_t algo_remove_close_peaks(const int32_t *p_arr,
                                        int32_t *p_peaks, int32_t count,
                                        int32_t min_dist)
{
    int32_t i, j;
    for (i = 0; i < count - 1; i++)
    {
        for (j = i + 1; j < count; j++)
        {
            int32_t dist = p_peaks[j] - p_peaks[i];
            if (dist < 0) dist = -dist;
            if (dist < min_dist)
            {
                /* Remove the one with lower amplitude */
                if (p_arr[p_peaks[i]] < p_arr[p_peaks[j]])
                {
                    /* Remove i: shift down */
                    int32_t k;
                    for (k = i; k < count - 1; k++)
                        p_peaks[k] = p_peaks[k + 1];
                    count--;
                    i--;
                    break;
                }
                else
                {
                    /* Remove j: shift down */
                    int32_t k;
                    for (k = j; k < count - 1; k++)
                        p_peaks[k] = p_peaks[k + 1];
                    count--;
                    j--;
                }
            }
        }
    }
    return count;
}

/* -----------------------------------------------------------------------
 * Main HR/SpO2 calculation on the current s_red_buf / s_ir_buf (500 samples)
 * ----------------------------------------------------------------------- */
static void algo_calculate(int32_t *p_hr,   int8_t *p_hr_valid,
                            int32_t *p_spo2, int8_t *p_spo2_valid)
{
#define ALGO_MA4   MAX30102_ALGO_MA4_SIZE   /* 4 */
#define ALGO_HAMM  5                        /* Hamming size */
#define ALGO_PEAK_MAX  20

    int32_t i, k;
    int32_t ir_mean, red_mean;
    int64_t ir_ac_sq_sum, red_ac_sq_sum;
    int32_t ir_ac_sq, red_ac_sq;
    int64_t ir_abs_sum, red_abs_sum;
    int32_t ratio_avg;
    int32_t peaks[ALGO_PEAK_MAX];
    int32_t peak_cnt;
    int32_t n_dx  = (int32_t)(ALGO_BUF - ALGO_MA4);  /* 496 */
    int32_t peak_intervals_sum;
    int32_t n_top;

    *p_hr_valid   = 0;
    *p_spo2_valid = 0;
    *p_hr         = 0;
    *p_spo2       = 0;

    /* ---- Step 1: DC removal (subtract mean) ---- */
    ir_mean  = 0;
    red_mean = 0;
    for (i = 0; i < (int32_t)ALGO_BUF; i++)
    {
        ir_mean  += (int32_t)s_ir_buf[i];
        red_mean += (int32_t)s_red_buf[i];
    }
    ir_mean  /= (int32_t)ALGO_BUF;
    red_mean /= (int32_t)ALGO_BUF;

    for (i = 0; i < (int32_t)ALGO_BUF; i++)
    {
        an_x[i] = (int32_t)s_ir_buf[i]  - ir_mean;
        an_y[i] = (int32_t)s_red_buf[i] - red_mean;
    }

    /* ---- Step 2: 4-point moving average on IR ---- */
    for (i = 0; i < n_dx; i++)
        an_dx[i] = (an_x[i] + an_x[i+1] + an_x[i+2] + an_x[i+3]) / 4;

    /* ---- Step 3: First derivative ---- */
    for (i = n_dx - 1; i > 0; i--)
        an_dx[i] = an_dx[i] - an_dx[i - 1];

    /* ---- Step 4: 2-point moving average on derivative ---- */
    for (i = 0; i < n_dx - 1; i++)
        an_dx[i] = (an_dx[i] + an_dx[i + 1]) / 2;

    /* ---- Step 5: Hamming window (applied inverted, to find valleys) ---- */
    for (i = 0; i < n_dx - (int32_t)ALGO_HAMM; i++)
    {
        int32_t sum = 0;
        for (k = 0; k < (int32_t)ALGO_HAMM; k++)
            sum -= (int32_t)auw_hamm[k] * an_dx[i + k];
        an_dx[i] = sum / 1024;
    }

    /* ---- Step 6: Find threshold (30% of peak amplitude) ---- */
    /* Use simple amplitude threshold */
    {
        int32_t max_val = 0;
        for (i = 0; i < n_dx; i++)
            if (an_dx[i] > max_val) max_val = an_dx[i];

        int32_t threshold = max_val * 3 / 10;   /* 30% of max */
        if (threshold < 10) threshold = 10;

        /* ---- Step 7: Find peaks ---- */
        peak_cnt = algo_peaks_above_min(an_dx, n_dx, threshold,
                                         peaks, ALGO_PEAK_MAX);

        /* Remove peaks closer than 300ms (0.3s × 100Hz = 30 samples) */
        if (peak_cnt > 1)
            peak_cnt = algo_remove_close_peaks(an_dx, peaks, peak_cnt, 30);

        /* 缓存 HR 峰位置供 upstroke 使用 */
        s_hr_peak_cnt = (peak_cnt > UPSTROKE_HR_PEAK_MAX) ? UPSTROKE_HR_PEAK_MAX : peak_cnt;
        for (i = 0; i < s_hr_peak_cnt; i++)
            s_hr_peaks[i] = peaks[i];
    }

    /* ---- Step 8: Calculate HR from top 5 intervals ---- */
    if (peak_cnt >= 2)
    {
        /* Sort peaks ascending by index (they usually are already) */
        /* Take up to 5 peaks */
        n_top = (peak_cnt > 5) ? 5 : peak_cnt;

        /* Use the last n_top peaks for more recent data */
        int32_t base = peak_cnt - n_top;
        peak_intervals_sum = 0;
        for (i = 0; i < n_top - 1; i++)
            peak_intervals_sum += peaks[base + i + 1] - peaks[base + i];

        if (n_top >= 2 && peak_intervals_sum > 0)
        {
            int32_t avg_interval = peak_intervals_sum / (n_top - 1);
            *p_hr       = (int32_t)MAX30102_ALGO_FS * 60 / avg_interval;
            *p_hr_valid = 1;
        }
    }

    /* ---- Step 9: SpO2 calculation ---- */
    /* AC component: peak-to-peak of 4-pt MA filtered signal */
    /* DC component: mean (already computed as ir_mean / red_mean) */

    ir_abs_sum  = 0;
    red_abs_sum = 0;
    for (i = 0; i < (int32_t)ALGO_BUF; i++)
    {
        ir_abs_sum  += (int64_t)max30102_abs_i32(an_x[i]);
        red_abs_sum += (int64_t)max30102_abs_i32(an_y[i]);
    }

    {
        int32_t ir_clip  = (int32_t)((ir_abs_sum  / (int64_t)ALGO_BUF) * 3LL);
        int32_t red_clip = (int32_t)((red_abs_sum / (int64_t)ALGO_BUF) * 3LL);

        if (ir_clip < 64)  ir_clip = 64;
        if (red_clip < 64) red_clip = 64;

        ir_ac_sq_sum  = 0;
        red_ac_sq_sum = 0;
        for (i = 0; i < (int32_t)ALGO_BUF; i++)
        {
            int32_t ir_abs  = max30102_abs_i32(an_x[i]);
            int32_t red_abs = max30102_abs_i32(an_y[i]);

            if (ir_abs > ir_clip)   ir_abs = ir_clip;
            if (red_abs > red_clip) red_abs = red_clip;

            ir_ac_sq_sum  += (int64_t)ir_abs  * (int64_t)ir_abs;
            red_ac_sq_sum += (int64_t)red_abs * (int64_t)red_abs;
        }
    }

    ir_ac_sq  = (int32_t)(ir_ac_sq_sum  / (int64_t)ALGO_BUF);
    red_ac_sq = (int32_t)(red_ac_sq_sum / (int64_t)ALGO_BUF);

    if (ir_mean > 0 && red_mean > 0 && ir_ac_sq > 0)
    {
        /*
         * ratio = (sqrt(red_ac_sq)/red_mean) / (sqrt(ir_ac_sq)/ir_mean)
         * Approximated as: ratio = (red_ac_sq * ir_mean^2) / (ir_ac_sq * red_mean^2)
         * scaled by 100 to use as index into lookup table.
         *
         * Simplified integer approach matching Maxim reference:
         * ratio_avg = 100 * sqrt(red_ac_sq) * ir_mean / (sqrt(ir_ac_sq) * red_mean)
         */

        /* Use integer approximation: sqrt via Newton, or use squared ratio */
        /* ratio^2 = (red_ac_sq / red_mean^2) / (ir_ac_sq / ir_mean^2)  */
        /* ratio   = sqrt(red_ac_sq) * ir_mean / (sqrt(ir_ac_sq) * red_mean) × 100 */

        uint32_t sqrt_ir  = max30102_isqrt_u64((uint64_t)(ir_ac_sq  > 0 ? ir_ac_sq  : 0));
        uint32_t sqrt_red = max30102_isqrt_u64((uint64_t)(red_ac_sq > 0 ? red_ac_sq : 0));
        uint64_t denom = (uint64_t)sqrt_ir * (uint64_t)(red_mean > 0 ? red_mean : 1);
        if (denom > 0)
        {
            ratio_avg = (int32_t)(((uint64_t)sqrt_red * (uint64_t)ir_mean * 100ULL)
                                  / denom);

            /* Clamp to table range */
            if (ratio_avg < 0)   ratio_avg = 0;
            if (ratio_avg > 183) ratio_avg = 183;

            *p_spo2       = (int32_t)uch_spo2_table[ratio_avg];
            *p_spo2_valid = 1;

            /* ---- 存储光学参数供 glucose_nir 模块使用 ---- */
            /* PI = RMS(AC_IR) / DC_IR × 100 (%) */
            {
                float pi_ir_inst = (float)sqrt_ir / (float)ir_mean * 100.0f;
                float pi_red_inst = (float)sqrt_red / (float)red_mean * 100.0f;
                float r_inst  = (float)ratio_avg / 100.0f;
                float upstroke_inst = max30102_calc_upstroke_ms();
                uint8_t optical_sample_reasonable;

                if (pi_ir_inst < 0.05f)  pi_ir_inst = 0.05f;
                if (pi_ir_inst > MAX30102_OPTICAL_PI_CLIP_MAX)  pi_ir_inst = MAX30102_OPTICAL_PI_CLIP_MAX;
                if (pi_red_inst < 0.05f) pi_red_inst = 0.05f;
                if (pi_red_inst > MAX30102_OPTICAL_PI_CLIP_MAX) pi_red_inst = MAX30102_OPTICAL_PI_CLIP_MAX;
                if (r_inst < 0.0f)       r_inst = 0.0f;
                if (r_inst > 1.83f)      r_inst = 1.83f;
                if (upstroke_inst < 0.0f) upstroke_inst = 0.0f;

                /* upstroke 仅在 PI 足够高（信号质量好）时才可信 */
                #define UPSTROKE_PI_GATE  1.0f   /* PI < 1% 时 PPG 太弱，upstroke 不可靠 */
                uint8_t upstroke_trustworthy = (upstroke_inst > 0.0f && pi_ir_inst >= UPSTROKE_PI_GATE);
                optical_sample_reasonable = max30102_optical_sample_reasonable(pi_ir_inst, pi_red_inst,
                                                                               r_inst, *p_hr_valid,
                                                                               *p_spo2_valid);

                if (!optical_sample_reasonable)
                {
                    s_optical_seed_count = 0U;
                    MAX30102_LOG("[MAX30102] Optical sample rejected: PIir=%.3f PIred=%.3f R=%.3f HRv=%d SpO2v=%d\r\n",
                                 pi_ir_inst, pi_red_inst, r_inst, (int)*p_hr_valid, (int)*p_spo2_valid);
                }
                else if (!s_optical_ready)
                {
                    if (s_optical_seed_count == 0U)
                    {
                        s_last_pi      = pi_ir_inst;
                        s_last_pi_red  = pi_red_inst;
                        s_last_r_ratio = r_inst;
                    }
                    else
                    {
                        s_last_pi      = s_last_pi * 0.60f + pi_ir_inst * 0.40f;
                        s_last_pi_red  = s_last_pi_red * 0.60f + pi_red_inst * 0.40f;
                        s_last_r_ratio = s_last_r_ratio * 0.60f + r_inst * 0.40f;
                    }

                    if (upstroke_trustworthy)
                    {
                        s_last_upstroke_ms = upstroke_inst;
                    }

                    if (s_optical_seed_count < MAX30102_OPTICAL_WARMUP_SAMPLES)
                    {
                        s_optical_seed_count++;
                    }

                    if (s_optical_seed_count >= MAX30102_OPTICAL_WARMUP_SAMPLES)
                    {
                        s_optical_ready = 1U;
                    }
                }
                else
                {
                    s_last_pi          = s_last_pi * 0.70f + pi_ir_inst * 0.30f;
                    s_last_pi_red      = s_last_pi_red * 0.70f + pi_red_inst * 0.30f;
                    s_last_r_ratio     = s_last_r_ratio * 0.70f + r_inst * 0.30f;
                    if (upstroke_trustworthy)
                    {
                        if (s_last_upstroke_ms <= 0.0f)
                            s_last_upstroke_ms = upstroke_inst;   /* 首个有效值直接赋值 */
                        else
                            s_last_upstroke_ms = s_last_upstroke_ms * 0.65f + upstroke_inst * 0.35f;
                    }
                }
            }
        }
    }

    /* Sanity check */
    if (*p_hr_valid && (*p_hr < 30 || *p_hr > 250))
    {
        *p_hr_valid = 0;
        *p_hr       = 0;
    }
    if (*p_spo2_valid && (*p_spo2 < 70 || *p_spo2 > 100))
    {
        *p_spo2_valid = 0;
        *p_spo2       = 0;
    }
}

/* =====================================================================
 * Public API: bsp_max30102_get_hr_spo2
 * ===================================================================== */

/**
 * @brief  采集样本并计算心率/血氧（完全封装，上层无感知缓冲区）
 * @note   首次调用：采集 500 个样本（约 5s），然后计算
 *         后续调用：丢弃最旧 100 个，补充 100 个新样本（约 1s 更新），再计算
 */
uint8_t bsp_max30102_get_hr_spo2(int32_t *p_hr,   int8_t *p_hr_valid,
                                  int32_t *p_spo2, int8_t *p_spo2_valid)
{
    uint8_t ret;
    uint32_t i;

    if (p_hr == NULL || p_hr_valid == NULL ||
        p_spo2 == NULL || p_spo2_valid == NULL)
    {
        return MAX30102_ERR_PARAM;
    }

    if (!s_buf_filled)
    {
        /* 首次采集前刷新 FIFO：清除调度器等待期间积累的溢出数据
         * 若不刷新，FIFO 满时 WR_PTR == RD_PTR，被 read_fifo 误判为空死锁 */
        max30102_write(MAX30102_REG_FIFO_WR_PTR, 0x00U);
        max30102_write(MAX30102_REG_OVF_COUNTER, 0x00U);
        max30102_write(MAX30102_REG_FIFO_RD_PTR, 0x00U);
        max30102_idle_delay_ms(20U);   /* 等待 ~2 个新样本进入 FIFO，同时维持 UI/触摸/串口响应 */

        /* First call: collect full 500-sample buffer */
        MAX30102_LOG("[HR/SpO2] Collecting %u samples (approx 3.2s)...\r\n",
                     (unsigned int)ALGO_BUF);
        ret = algo_collect(s_red_buf, s_ir_buf, ALGO_BUF);
        if (ret != MAX30102_OK) return ret;
        s_buf_filled = 1;
        MAX30102_LOG("[HR/SpO2] Buffer ready, calculating...\r\n");
    }
    else
    {
        /* Subsequent calls: slide window — drop first 200, shift left, add 200 new */
        uint32_t shift = MAX30102_ALGO_SLIDE;
        uint32_t keep  = ALGO_BUF - shift;      /* 300 */

        for (i = 0; i < keep; i++)
        {
            s_red_buf[i] = s_red_buf[i + shift];
            s_ir_buf[i]  = s_ir_buf[i + shift];
        }
        ret = algo_collect(s_red_buf + keep, s_ir_buf + keep, shift);
        if (ret != MAX30102_OK) return ret;
    }

    /* Run calculation on current buffer */
    algo_calculate(p_hr, p_hr_valid, p_spo2, p_spo2_valid);

    /* ---- HR median filter ---- */
    static int32_t s_hr_hist[MAX30102_ALGO_SMOOTH_N];
    static uint8_t s_hr_hist_cnt = 0;
    static uint8_t s_hr_invalid_streak = 0;

    if (*p_hr_valid)
    {
        s_hr_invalid_streak = 0U;
        /* Push into circular history */
        uint8_t idx = s_hr_hist_cnt % MAX30102_ALGO_SMOOTH_N;
        s_hr_hist[idx] = *p_hr;
        s_hr_hist_cnt++;

        /* Only apply filter when we have enough samples */
        if (s_hr_hist_cnt >= MAX30102_ALGO_SMOOTH_N)
        {
            /* Copy and sort to find median */
            int32_t tmp[MAX30102_ALGO_SMOOTH_N];
            uint8_t m, n2;
            for (m = 0; m < MAX30102_ALGO_SMOOTH_N; m++)
                tmp[m] = s_hr_hist[m];

            /* Bubble sort (N=5, negligible cost) */
            for (m = 0; m < MAX30102_ALGO_SMOOTH_N - 1; m++)
            {
                for (n2 = 0; n2 < MAX30102_ALGO_SMOOTH_N - 1 - m; n2++)
                {
                    if (tmp[n2] > tmp[n2 + 1])
                    {
                        int32_t t = tmp[n2];
                        tmp[n2]   = tmp[n2 + 1];
                        tmp[n2 + 1] = t;
                    }
                }
            }
            *p_hr = tmp[MAX30102_ALGO_SMOOTH_N / 2];   /* median */
        }
    }
    else
    {
        if (s_hr_invalid_streak < 255U)
        {
            s_hr_invalid_streak++;
        }

        /* 单次失锁先保留历史，连续失锁再清空，避免轻微抖动导致 HR 平滑完全重来 */
        if (s_hr_invalid_streak >= 2U)
        {
            s_hr_hist_cnt = 0U;
        }
    }

    MAX30102_LOG("[HR/SpO2] HR=%d (valid=%d)  SpO2=%d%% (valid=%d)  PI=%.2f%%  R=%.3f\r\n",
                 (int)*p_hr, (int)*p_hr_valid,
                 (int)*p_spo2, (int)*p_spo2_valid,
                 s_last_pi, s_last_r_ratio);

    return MAX30102_OK;
}

/* =====================================================================
 * Public API: bsp_max30102_get_optical_params
 * 供 glucose_nir 模块读取原始光学参数，上层业务不应直接调用
 * ===================================================================== */
uint8_t bsp_max30102_get_optical_params(float *pi_percent, float *r_ratio)
{
    if (pi_percent == NULL || r_ratio == NULL)
        return MAX30102_ERR_PARAM;

    if (!s_optical_ready)
        return MAX30102_ERR_NOT_READY;

    *pi_percent = s_last_pi;
    *r_ratio    = s_last_r_ratio;
    return MAX30102_OK;
}

uint8_t bsp_max30102_get_capture_features(max30102_capture_features_t *features)
{
    if (features == NULL)
    {
        return MAX30102_ERR_PARAM;
    }

    if (!s_optical_ready)
    {
        return MAX30102_ERR_NOT_READY;
    }

    features->r_red_ir       = s_last_r_ratio;
    features->pi_red_percent = s_last_pi_red;
    features->pi_ir_percent  = s_last_pi;
    features->upstroke_ms    = s_last_upstroke_ms;
    return MAX30102_OK;
}
