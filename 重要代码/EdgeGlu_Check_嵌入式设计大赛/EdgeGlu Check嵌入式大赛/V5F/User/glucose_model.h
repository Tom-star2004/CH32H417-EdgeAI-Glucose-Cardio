/*
 * glucose_model.h
 * 无创血糖预测 - 双模型 + 三路融合架构
 *
 * 理论基础: 代谢热整合理论 (MHC)
 * 输入特征: BMR / SpO2 / HR / BV / Temperature
 *
 * 模块包含:
 *   1. BMR 计算 (Harris-Benedict 修订版)
 *   2. 多元线性回归血糖预测 (最小二乘法拟合系数，直接写入C代码)
 *   3. 近红外粗定位 (MAX30102 BV + SpO2 简化 Beer-Lambert 模型)
 *   4. 个性化校准 (最多3点线性校准: y = a*x + b)
 *   5. 三路融合决策 (LR + NN 均落入 NIR 范围才输出均值)
 */

#ifndef GLUCOSE_MODEL_H
#define GLUCOSE_MODEL_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

/* ============================================================
 * 用户体征参数 (上电前配置一次，用于 BMR 计算)
 * ============================================================ */
typedef struct {
    float   weight_kg;   /* 体重 (kg) */
    float   height_cm;   /* 身高 (cm) */
    float   age_years;   /* 年龄 (岁) */
    uint8_t is_male;     /* 1 = 男性, 0 = 女性 */
} user_profile_t;

/* ============================================================
 * Task 2: BMR 计算 (Harris-Benedict 修订版)
 * 男性: 88.362 + 13.397*W + 4.799*H - 5.677*A
 * 女性: 447.593 + 9.247*W + 3.098*H - 4.330*A
 * ============================================================ */
float calc_bmr(const user_profile_t *profile);

/* ============================================================
 * Task 2: 多元线性回归血糖预测
 * 系数通过最小二乘法拟合 glucose_training_data_v2.csv 得到:
 *   glucose = -0.0009*BMR - 0.22*SpO2 + 0.040*HR - 0.38*BV + 0.28*Temp + 16.20
 *
 * 参数:
 *   bmr  — 基础代谢率 (kcal/day), 推荐范围 [1050, 2300]
 *   spo2 — 末梢血氧饱和度 (%), 推荐范围 [92, 100]
 *   hr   — 心率 (bpm),         推荐范围 [40, 135]
 *   bv   — 灌注指数 PI (%),    推荐范围 [0.2, 8.0]
 *   temp — 皮肤/体温 (°C),    推荐范围 [35.5, 39.5]
 * 返回: 线性回归血糖预测值 (mmol/L), 已 clamp 至 [2.0, 25.0]
 * ============================================================ */
float glucose_linear_regression(float bmr, float spo2, float hr,
                                float bv, float temp);

/* ============================================================
 * Task 3: 近红外粗定位
 * 原理: MAX30102 BV (灌注指数 = AC/DC) 与血管微循环状态正相关
 *       BV 越低 → 微循环障碍 → 胰岛素抵抗 → 血糖越高
 *       SpO2 辅助修正低氧对血糖的影响
 *
 * 输出:
 *   center     — 粗定位中心值 (mmol/L)
 *   half_width — 置信半径, 默认 ±3.0 mmol/L
 * ============================================================ */
void glucose_nir_crude_range(float bv, float spo2,
                             float *center, float *half_width);

/* ============================================================
 * Task 4: 个性化校准 (最多 3 点, 线性拟合 y_real = a * y_pred + b)
 * ============================================================ */

/**
 * @brief 添加一个校准点
 * @param measured_real    用户实测真实血糖值 (mmol/L)  - 来自末梢血糖仪
 * @param model_predicted  此时刻模型融合输出值 (mmol/L) - 来自 glucose_fusion()
 * @note  超过3点时以 FIFO 策略替换最旧的点并重新拟合系数
 */
void glucose_calib_add_point(float measured_real, float model_predicted);

/** @brief 清除所有校准点，恢复默认 (a=1, b=0) */
void glucose_calib_reset(void);

/**
 * @brief 对模型输出施加个性化校准修正
 * @param model_output  模型融合输出值 (mmol/L)
 * @return 校准后血糖值 (mmol/L), 已 clamp 至 [2.0, 25.0]
 */
float glucose_calib_apply(float model_output);

/** @brief 通过 printf 打印当前校准状态 */
void glucose_calib_print(void);

/* ============================================================
 * Task 5: 三路融合决策
 * 判断逻辑:
 *   LR 结果 AND NN 结果均落入 NIR 范围 → 输出均值 (最可信)
 *   仅 LR 落入范围                    → 输出 LR 结果
 *   仅 NN 落入范围                    → 输出 NN 结果
 *   均超出 NIR 范围                   → 返回 -1 (信号质量差)
 *
 * 参数:
 *   lr_result  — 线性回归预测值 (mmol/L)
 *   nn_result  — 神经网络预测值 (mmol/L)
 *   nir_center — 粗定位中心值
 *   nir_hw     — 粗定位半径 (half-width)
 *   output     — 融合输出值 (仅 return >= 0 时有效)
 *
 * 返回:
 *    0 — 双模型有效, output = (LR + NN) / 2
 *    1 — 仅 LR 有效, output = LR
 *    2 — 仅 NN 有效, output = NN
 *   -1 — 均无效,    output = 0, 需提示重测
 * ============================================================ */
int glucose_fusion(float lr_result, float nn_result,
                   float nir_center, float nir_hw,
                   float *output);

#ifdef __cplusplus
}
#endif

#endif /* GLUCOSE_MODEL_H */
