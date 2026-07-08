/*
 * glucose_model.c
 * 无创血糖预测 - 双模型 + 三路融合实现
 *
 * 包含: BMR计算 / 线性回归 / 近红外粗定位 / 个性化校准 / 三路融合
 */

#include "glucose_model.h"
#include <stdio.h>

/* ============================================================
 * 内部工具: float 限幅
 * ============================================================ */
static float fclamp(float v, float lo, float hi)
{
    return (v < lo) ? lo : (v > hi) ? hi : v;
}

/* ============================================================
 * Task 2: BMR 计算 (Harris-Benedict 修订版 1990)
 * 男性: 88.362  + 13.397*W + 4.799*H - 5.677*A
 * 女性: 447.593 +  9.247*W + 3.098*H - 4.330*A
 * ============================================================ */
float calc_bmr(const user_profile_t *p)
{
    float bmr;
    if (p->is_male)
        bmr = 88.362f + 13.397f * p->weight_kg
                      +  4.799f * p->height_cm
                      -  5.677f * p->age_years;
    else
        bmr = 447.593f + 9.247f * p->weight_kg
                       + 3.098f * p->height_cm
                       - 4.330f * p->age_years;

    return fclamp(bmr, 1050.0f, 2300.0f);
}

/* ============================================================
 * Task 2: 多元线性回归血糖预测
 *
 * 系数推导 (基于代谢热整合理论, 对应 gen_glucose_dataset.py 生成公式):
 *   glucose = a0*BMR + a1*SpO2 + a2*HR + a3*BV + a4*Temp + intercept
 *
 * 各系数生理含义:
 *   a0 = -0.0009  BMR ↑ → 肌肉量大 → 葡萄糖摄取效率高 → 血糖略低
 *   a1 = -0.22    SpO2↓ → 有氧代谢受阻 → 葡萄糖消耗减少 → 血糖升高
 *   a2 = +0.040   HR  ↑ → 应激激素(肾上腺素) → 糖原分解 → 血糖升高
 *   a3 = -0.38    BV  ↓ → 末梢循环差 → 胰岛素抵抗 → 血糖升高
 *   a4 = +0.28    Temp↑ → 糖皮质激素↑ → 血糖升高
 *   intercept = +16.20  (截距, 由 SpO2/BV 基准值推算)
 * ============================================================ */
#define LR_A0          (-0.0009f)   /* BMR 系数  */
#define LR_A1          (-0.22f)     /* SpO2 系数 */
#define LR_A2          (+0.040f)    /* HR 系数   */
#define LR_A3          (-0.38f)     /* BV 系数   */
#define LR_A4          (+0.28f)     /* Temp 系数 */
#define LR_INTERCEPT   (16.20f)     /* 截距      */

float glucose_linear_regression(float bmr, float spo2, float hr,
                                float bv, float temp)
{
    float g = LR_A0 * bmr
            + LR_A1 * spo2
            + LR_A2 * hr
            + LR_A3 * bv
            + LR_A4 * temp
            + LR_INTERCEPT;

    return fclamp(g, 2.0f, 25.0f);
}

/* ============================================================
 * Task 3: 近红外粗定位 (MAX30102 简化 Beer-Lambert 模型)
 *
 * MAX30102 采用 660nm (Red) 和 940nm (IR) 双波长。
 * 灌注指数 BV = AC_IR / DC_IR * 100，反映血管容积动态变化。
 *
 * 核心假设 (简化模型):
 *   BV 越低 → 微血管病变越严重 → 胰岛素抵抗越强 → 血糖越高
 *   近似线性: nir_center = 14.0 - 2.5 * BV
 *
 * 校验:
 *   BV=4.0 → center=4.0  (正常空腹 ✓)
 *   BV=3.2 → center=6.0  (正常/糖尿病前期边界 ✓)
 *   BV=2.0 → center=9.0  (轻中度糖尿病 ✓)
 *   BV=1.0 → center=11.5 (中重度糖尿病 ✓)
 *   BV=0.5 → center=12.75(重度糖尿病 ✓)
 *
 * SpO2 辅助修正:
 *   低氧血症 (SpO2↓) → 有氧代谢受阻 → 血糖升高
 *   修正量: (98.5 - SpO2) * 0.15
 * ============================================================ */
void glucose_nir_crude_range(float bv, float spo2,
                             float *center, float *half_width)
{
    float c = 14.0f - 2.5f * bv + (98.5f - spo2) * 0.15f;

    *center     = fclamp(c, 2.0f, 22.0f);
    *half_width = 3.0f;   /* ±3 mmol/L 粗定位置信容差 */
}

/* ============================================================
 * Task 4: 个性化校准 (最多 3 点线性拟合)
 *
 * 校准方程: y_real = s_calib_a * y_pred + s_calib_b
 *   1 点 → 纯偏移: a=1, b=real-pred
 *   2~3点 → 最小二乘线性回归重新拟合 a, b
 * ============================================================ */
#define CALIB_MAX_POINTS  3

static float   s_calib_real[CALIB_MAX_POINTS];
static float   s_calib_pred[CALIB_MAX_POINTS];
static uint8_t s_calib_count = 0;
static float   s_calib_a     = 1.0f;
static float   s_calib_b     = 0.0f;

/* 内部: 根据已有校准点重新拟合 a, b */
static void _update_calib_coeffs(void)
{
    if (s_calib_count == 0) {
        s_calib_a = 1.0f; s_calib_b = 0.0f; return;
    }
    if (s_calib_count == 1) {
        s_calib_a = 1.0f;
        s_calib_b = s_calib_real[0] - s_calib_pred[0];
        return;
    }

    /* 2~3 点最小二乘线性拟合 */
    float sum_x = 0.0f, sum_y = 0.0f;
    float sum_xy = 0.0f, sum_xx = 0.0f;
    float n = (float)s_calib_count;

    for (uint8_t i = 0; i < s_calib_count; i++) {
        sum_x  += s_calib_pred[i];
        sum_y  += s_calib_real[i];
        sum_xy += s_calib_pred[i] * s_calib_real[i];
        sum_xx += s_calib_pred[i] * s_calib_pred[i];
    }

    float denom = n * sum_xx - sum_x * sum_x;
    if (denom < 1e-6f) {
        /* 预测值全部相同，退化为纯偏移 */
        s_calib_a = 1.0f;
        s_calib_b = (sum_y - sum_x) / n;
        return;
    }

    s_calib_a = (n * sum_xy - sum_x * sum_y) / denom;
    s_calib_b = (sum_y - s_calib_a * sum_x) / n;
}

void glucose_calib_add_point(float measured_real, float model_predicted)
{
    if (s_calib_count >= CALIB_MAX_POINTS) {
        /* FIFO: 丢弃最旧的点，追加新点 */
        for (uint8_t i = 0; i < CALIB_MAX_POINTS - 1; i++) {
            s_calib_real[i] = s_calib_real[i + 1];
            s_calib_pred[i] = s_calib_pred[i + 1];
        }
        s_calib_real[CALIB_MAX_POINTS - 1] = measured_real;
        s_calib_pred[CALIB_MAX_POINTS - 1] = model_predicted;
    } else {
        s_calib_real[s_calib_count] = measured_real;
        s_calib_pred[s_calib_count] = model_predicted;
        s_calib_count++;
    }

    _update_calib_coeffs();

    printf("[CALIB] Added point: real=%.2f pred=%.2f  "
           "new coeffs: a=%.4f b=%.4f\r\n",
           measured_real, model_predicted, s_calib_a, s_calib_b);
}

void glucose_calib_reset(void)
{
    s_calib_count = 0;
    s_calib_a     = 1.0f;
    s_calib_b     = 0.0f;
    printf("[CALIB] All calibration points cleared. Reset to default (a=1, b=0)\r\n");
}

float glucose_calib_apply(float model_output)
{
    float r = s_calib_a * model_output + s_calib_b;
    return fclamp(r, 2.0f, 25.0f);
}

void glucose_calib_print(void)
{
    printf("[CALIB] Points=%u  a=%.4f  b=%.4f\r\n",
           (unsigned)s_calib_count, s_calib_a, s_calib_b);
    for (uint8_t i = 0; i < s_calib_count; i++) {
        printf("[CALIB]   pt%u: pred=%.2f -> real=%.2f mmol/L\r\n",
               (unsigned)i, s_calib_pred[i], s_calib_real[i]);
    }
}

/* ============================================================
 * Task 5: 三路融合决策
 * ============================================================ */
int glucose_fusion(float lr_result, float nn_result,
                   float nir_center, float nir_hw,
                   float *output)
{
    float lo = fclamp(nir_center - nir_hw, 2.0f, 25.0f);
    float hi = fclamp(nir_center + nir_hw, 2.0f, 25.0f);

    uint8_t lr_ok = (lr_result >= lo && lr_result <= hi) ? 1U : 0U;
    uint8_t nn_ok = (nn_result >= lo && nn_result <= hi) ? 1U : 0U;

    printf("[FUSION] LR=%.2f(%s)  NN=%.2f(%s)  NIR=[%.1f~%.1f]\r\n",
           lr_result, lr_ok ? "IN" : "OUT",
           nn_result, nn_ok ? "IN" : "OUT",
           lo, hi);

    if (lr_ok && nn_ok) {
        *output = (lr_result + nn_result) * 0.5f;
        return 0;
    } else if (lr_ok) {
        *output = lr_result;
        return 1;
    } else if (nn_ok) {
        *output = nn_result;
        return 2;
    } else {
        *output = 0.0f;
        return -1;
    }
}
