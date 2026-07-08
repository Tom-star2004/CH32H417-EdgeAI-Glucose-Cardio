/*
 * glucose_nir.h
 * MAX30102 近红外光学粗定位血糖模块
 *
 * 理论依据 (简化 Beer-Lambert):
 *   - IR 灌注指数 PI = RMS(AC_IR)/DC_IR × 100
 *       PI ↓ → 末梢微循环障碍 → 胰岛素抵抗 → 血糖 ↑
 *   - 光学比值 R = (AC_Red/DC_Red) / (AC_IR/DC_IR)
 *       R ↑ → SpO2 ↓ → 有氧代谢受阻 → 血糖 ↑
 *
 * 算法策略 (优化版):
 *   双参数分段线性插值 + 置信度加权融合
 *   → 输出粗定位中心值 center 和置信半径 half_width
 *   → 置信半径由两参数一致性自动调整 (一致 ±2.5, 发散 ±3.5)
 *
 * 低耦合设计:
 *   上层只需调用 glucose_nir_measure() 一个接口
 *   内部自动调用 bsp_max30102_get_optical_params() 读取 MAX30102 数据
 *   上层完全不感知底层光学参数
 */

#ifndef GLUCOSE_NIR_H
#define GLUCOSE_NIR_H

#include <stdint.h>

/* =========================================================
 * 粗定位结果结构体
 * ========================================================= */
typedef struct {
    float   center;      /* 粗定位中心血糖值  (mmol/L) */
    float   half_width;  /* 置信半径          (mmol/L) */
    float   low;         /* 有效下限 = center - half_width */
    float   high;        /* 有效上限 = center + half_width */
    float   pi;          /* 本次使用的 PI 值  (%), 调试用  */
    float   r_ratio;     /* 本次使用的 R 值,  调试用        */
    uint8_t valid;       /* 1=结果有效, 0=光信号质量不足   */
} glucose_nir_result_t;

/* =========================================================
 * 主接口 (唯一对外接口)
 *
 * @brief  从 MAX30102 读取光学参数并计算血糖粗定位范围
 * @param  result  输出结果，仅 result.valid==1 时 center/low/high 有意义
 * @note   必须在 bsp_max30102_get_hr_spo2() 至少执行一次后调用
 *         执行时间 < 1ms (纯浮点计算，无 I2C 通信)
 * ========================================================= */
void glucose_nir_measure(glucose_nir_result_t *result);

#endif /* GLUCOSE_NIR_H */
