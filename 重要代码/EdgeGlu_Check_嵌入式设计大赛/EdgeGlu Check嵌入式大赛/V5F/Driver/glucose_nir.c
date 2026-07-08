/*
 * glucose_nir.c
 * MAX30102 近红外光学粗定位血糖算法实现
 *
 * 算法流程:
 *   Step 1  从 MAX30102 驱动读取 PI 和 R_ratio
 *   Step 2  PI  分段线性插值 → glucose_pi
 *   Step 3  R   分段线性插值 → glucose_r
 *   Step 4  加权融合: center = 0.65 × glucose_pi + 0.35 × glucose_r
 *   Step 5  一致性评估: 两参数偏差越大, half_width 越大
 *   Step 6  生理范围钳位 + 输出
 */

#include "glucose_nir.h"
#include "max30102.h"
#include <stdio.h>

/* =========================================================
 * 内部工具: 标量限幅
 * ========================================================= */
static float _fc(float v, float lo, float hi)
{
    return (v < lo) ? lo : (v > hi) ? hi : v;
}

/* =========================================================
 * 分段线性插值 (piecewise linear)
 * 在已知 (x[], y[]) 节点表之间做线性插值，端点外做外推钳位
 * ========================================================= */
static float _piecewise_linear(const float *xv, const float *yv,
                                uint8_t n, float x)
{
    /* 低于最小节点: 返回第一个 y */
    if (x <= xv[0]) return yv[0];
    /* 高于最大节点: 返回最后一个 y */
    if (x >= xv[n - 1U]) return yv[n - 1U];

    /* 找到所在区间 [i, i+1] */
    for (uint8_t i = 0U; i < (uint8_t)(n - 1U); i++)
    {
        if (x < xv[i + 1U])
        {
            /* 线性插值 y = y[i] + (y[i+1]-y[i]) / (x[i+1]-x[i]) * (x - x[i]) */
            float dx = xv[i + 1U] - xv[i];
            if (dx < 1e-6f) return yv[i];   /* 防除零 */
            return yv[i] + (yv[i + 1U] - yv[i]) * (x - xv[i]) / dx;
        }
    }
    return yv[n - 1U];
}

/* =========================================================
 * PI → 血糖映射节点表
 *
 * 生理依据:
 *   PI 越低 → 末梢血管充盈越差 → 组织灌注不足 → 胰岛素抵抗 → 血糖越高
 *   节点数据基于 MHC 理论和临床观察综合校正
 *
 *   PI(%)  : 0.15  0.40  0.80  1.50  2.50  3.50  5.00
 *   Glu(mM): 18.0  14.0  11.0   8.5   6.5   5.2   4.3
 * ========================================================= */
#define PI_KNOTS_N  7U
static const float PI_KNOTS_X[PI_KNOTS_N] = {0.15f, 0.40f, 0.80f, 1.50f, 2.50f, 3.50f, 5.00f};
static const float PI_KNOTS_Y[PI_KNOTS_N] = {18.0f, 14.0f, 11.0f,  8.5f,  6.5f,  5.2f,  4.3f};

/* =========================================================
 * R_ratio → 血糖映射节点表
 *
 * 生理依据:
 *   R ↑ → SpO2 ↓ → 有氧代谢受阻 → 葡萄糖消耗减少 → 血糖升高
 *   SpO2 参考: SpO2 ≈ 110 - 25×R  (Maxim 简化公式)
 *   节点数据基于 SpO2-血糖关联和训练集统计
 *
 *   R     : 0.44  0.52  0.62  0.72  0.82  0.94  1.10
 *   Glu(mM): 4.3   5.0   6.5   9.0  11.5  14.5  18.0
 * ========================================================= */
#define R_KNOTS_N  7U
static const float R_KNOTS_X[R_KNOTS_N] = {0.44f, 0.52f, 0.62f, 0.72f, 0.82f, 0.94f, 1.10f};
static const float R_KNOTS_Y[R_KNOTS_N] = { 4.3f,  5.0f,  6.5f,  9.0f, 11.5f, 14.5f, 18.0f};

/* =========================================================
 * PI 输入有效性门限
 * PI < MIN: 手指未放好或传感器脱落，拒绝计算
 * ========================================================= */
#define PI_MIN_VALID   0.05f   /* PI 低于此值视为无效信号 */
#define R_MIN_VALID    0.30f   /* R 低于此值视为异常 */
#define R_MAX_VALID    1.50f   /* R 高于此值视为异常 */

/* 权重: PI 灌注指数贡献 65%, R 光学比值贡献 35% */
#define WEIGHT_PI      0.65f
#define WEIGHT_R       0.35f

/* =========================================================
 * glucose_nir_measure — 唯一对外接口
 * ========================================================= */
void glucose_nir_measure(glucose_nir_result_t *result)
{
    if (result == NULL) return;

    /* 初始化为无效状态 */
    result->center     = 0.0f;
    result->half_width = 0.0f;
    result->low        = 0.0f;
    result->high       = 0.0f;
    result->pi         = 0.0f;
    result->r_ratio    = 0.0f;
    result->valid      = 0U;

    /* ---- Step 1: 从 MAX30102 驱动读取光学参数 ---- */
    float pi = 0.0f, r = 0.0f;
    uint8_t ret = bsp_max30102_get_optical_params(&pi, &r);
    if (ret != MAX30102_OK)
    {
        printf("[NIR] Optical params not ready (ret=%d)\r\n", (int)ret);
        return;
    }

    result->pi      = pi;
    result->r_ratio = r;

    /* ---- Step 2: 有效性检查 ---- */
    if (pi < PI_MIN_VALID)
    {
        printf("[NIR] PI=%.3f%% too low, finger off sensor?\r\n", pi);
        return;
    }
    if (r < R_MIN_VALID || r > R_MAX_VALID)
    {
        printf("[NIR] R=%.3f out of range [%.2f~%.2f]\r\n",
               r, R_MIN_VALID, R_MAX_VALID);
        return;
    }

    /* ---- Step 3: 分段线性插值 ---- */
    float glu_pi = _piecewise_linear(PI_KNOTS_X, PI_KNOTS_Y, PI_KNOTS_N, pi);
    float glu_r  = _piecewise_linear(R_KNOTS_X,  R_KNOTS_Y,  R_KNOTS_N, r);

    /* ---- Step 4: 加权融合 ---- */
    float center = WEIGHT_PI * glu_pi + WEIGHT_R * glu_r;
    center = _fc(center, 2.0f, 22.0f);

    /* ---- Step 5: 一致性评估 → 自适应置信半径 ----
     * 两参数估值差越小说明两路信号方向一致，置信度越高，半径越小
     * 差值分段:
     *   < 2.0 mmol/L: 高度一致 → hw = 2.5
     *   < 4.0 mmol/L: 基本一致 → hw = 3.0
     *   ≥ 4.0 mmol/L: 发散     → hw = 3.5 (仍可用，但要宽裕一些)
     */
    float diff = glu_pi - glu_r;
    if (diff < 0.0f) diff = -diff;   /* abs */

    float hw;
    if      (diff < 2.0f) hw = 2.5f;
    else if (diff < 4.0f) hw = 3.0f;
    else                  hw = 3.5f;

    /* ---- Step 6: 生理范围钳位 ---- */
    float lo = _fc(center - hw, 2.0f, 25.0f);
    float hi = _fc(center + hw, 2.0f, 25.0f);

    result->center     = center;
    result->half_width = hw;
    result->low        = lo;
    result->high       = hi;
    result->valid      = 1U;

    printf("[NIR] PI=%.2f%% R=%.3f | glu_pi=%.2f glu_r=%.2f diff=%.2f"
           " => center=%.2f hw=%.1f range=[%.2f~%.2f]\r\n",
           pi, r, glu_pi, glu_r, diff, center, hw, lo, hi);
}
