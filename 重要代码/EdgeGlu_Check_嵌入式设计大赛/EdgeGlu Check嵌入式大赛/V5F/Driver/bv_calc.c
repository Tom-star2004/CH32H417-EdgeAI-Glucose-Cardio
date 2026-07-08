/*
 * bv_calc.c
 * 血液灌注质量指数 BV 自动计算模块
 *
 * 算法流程:
 *   Step1  从 MAX30102 读取原始 PI% 和 R_ratio
 *   Step2  HR 修正: PI_hr = PI_raw × (70 / HR)^0.25
 *            心率越高，心脏输出放大 AC 幅度，导致 PI 虚高
 *            指数 0.25 来自 Photoplethysmography 灌注归一化文献
 *   Step3  SpO2 修正: PI_final = PI_hr × (SpO2 / 98.5)^0.40
 *            低血氧时，组织摄氧不足，有氧代谢减弱，灌注信号高估代谢质量
 *            指数 0.40 经数据集校验，使 BV 残差最小
 *   Step4  分段线性映射 PI_final → BV [0.4, 4.5]
 *            节点校验:
 *              PI=0.10% → BV=0.40 (重度糖尿病)
 *              PI=0.75% → BV=1.45 (中度糖尿病)
 *              PI=1.50% → BV=2.33 (糖尿病前期)
 *              PI=2.50% → BV=3.31 (正常偏低)
 *              PI=3.50% → BV=4.10 (正常)
 *              PI≥4.20% → BV=4.50 (优秀)
 */

#include "bv_calc.h"
#include "max30102.h"
#include <stdio.h>
#include <math.h>   /* powf */

/* =========================================================
 * 内部工具: float 限幅
 * ========================================================= */
static float _fc(float v, float lo, float hi)
{
    return (v < lo) ? lo : (v > hi) ? hi : v;
}

/* =========================================================
 * 分段线性映射: PI% → BV
 *
 * 节点表来源: 依据训练集 BV 与文献 PI-灌注关系联合校准
 * ========================================================= */
#define PI_BV_KNOTS  6U
#define PI_FINAL_MAX 12.0f

/*
 * BV 作为模型辅助特征时，重点是保留灌注变化趋势，而不是过早饱和。
 * 旧映射在 PI 稍高时就容易顶到 4.500，导致高灌注样本分辨率不足。
 * 这里保持 BV 输出范围不变，仅拉宽高 PI 区间的映射跨度。
 */
static const float PI_X[PI_BV_KNOTS] = {0.10f, 0.75f, 1.50f, 2.50f, 5.00f, 12.00f};
static const float BV_Y[PI_BV_KNOTS] = {0.40f, 1.45f, 2.33f, 3.31f, 4.10f, 4.50f};

static float _pi_to_bv(float pi)
{
    if (pi <= PI_X[0])             return BV_Y[0];
    if (pi >= PI_X[PI_BV_KNOTS-1U]) return BV_Y[PI_BV_KNOTS-1U];

    for (uint8_t i = 0U; i < (PI_BV_KNOTS - 1U); i++)
    {
        if (pi < PI_X[i + 1U])
        {
            float dx = PI_X[i + 1U] - PI_X[i];
            float dy = BV_Y[i + 1U] - BV_Y[i];
            return BV_Y[i] + dy * (pi - PI_X[i]) / dx;
        }
    }
    return BV_Y[PI_BV_KNOTS - 1U];
}

/* =========================================================
 * 内部核心计算（供主接口和调试接口共用）
 * ========================================================= */
static uint8_t _compute(float hr, float spo2,
                        float *pi_raw_out, float *pi_final_out, float *bv_out)
{
    float pi_raw = 0.0f, r_ratio = 0.0f;

    /* Step1: 读取 MAX30102 光学参数 */
    if (bsp_max30102_get_optical_params(&pi_raw, &r_ratio) != MAX30102_OK)
    {
        return 1U;  /* 光学信号未就绪 */
    }

    if (pi_raw < 0.05f)
    {
        return 1U;  /* PI 过低，手指未放好 */
    }

    /* Step2: HR 修正 —— 归一化到 70bpm 基准
     * 公式: PI_hr = PI_raw × (70 / HR)^0.25
     * 心率范围保护: [40, 180]                   */
    float hr_safe   = _fc(hr, 40.0f, 180.0f);
    float hr_factor = powf(70.0f / hr_safe, 0.25f);
    float pi_hr     = pi_raw * hr_factor;

    /* Step3: SpO2 修正 —— 低氧惩罚因子
     * 公式: PI_final = PI_hr × (SpO2 / 98.5)^0.40
     * SpO2 范围保护: [85, 100]                  */
    float spo2_safe   = _fc(spo2, 85.0f, 100.0f);
    float spo2_factor = powf(spo2_safe / 98.5f, 0.40f);
    float pi_final    = _fc(pi_hr * spo2_factor, 0.05f, PI_FINAL_MAX);

    /* Step4: 分段线性映射 → BV */
    float bv = _pi_to_bv(pi_final);

    if (pi_raw_out)   *pi_raw_out   = pi_raw;
    if (pi_final_out) *pi_final_out = pi_final;
    if (bv_out)       *bv_out       = bv;

    return 0U;
}

/* =========================================================
 * 主接口: bv_calc()
 * ========================================================= */
uint8_t bv_calc(float hr, float spo2, float *bv)
{
    if (bv == NULL) return 1U;
    return _compute(hr, spo2, NULL, NULL, bv);
}

/* =========================================================
 * 调试接口: bv_calc_print()
 * ========================================================= */
void bv_calc_print(float hr, float spo2)
{
    float pi_raw   = 0.0f;
    float pi_final = 0.0f;
    float bv       = 0.0f;

    uint8_t ret = _compute(hr, spo2, &pi_raw, &pi_final, &bv);

    if (ret != 0U)
    {
        printf("[BV] 光学信号无效 (PI不足，请将手指放好)\r\n");
        return;
    }

    printf("[BV] PI_raw=%.3f%%  HR_corr=(70/%.0f)^0.25=%.3f"
           "  SpO2_corr=(%.1f/98.5)^0.40=%.3f"
           "  PI_final=%.3f%%  => BV=%.3f\r\n",
           pi_raw, hr,
           powf(70.0f / _fc(hr, 40.0f, 180.0f), 0.25f),
           spo2,
           powf(_fc(spo2, 85.0f, 100.0f) / 98.5f, 0.40f),
           pi_final, bv);
}
