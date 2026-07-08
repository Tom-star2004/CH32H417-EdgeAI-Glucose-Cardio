/*
 * cardio_infer.h
 * 心血管状态分类推理接口 (Edge Impulse 模型 929764)
 *
 * 模型输入: heart_rate / spo2 / skin_temp / perfusion_index (4特征)
 * 模型输出: arrhythmia_risk / bradycardia / normal / tachycardia (4分类)
 *
 * 低耦合设计: 上层只调用 cardio_infer()，不感知任何 EI SDK 细节
 *
 * 编译要求:
 *   cardio_infer.cpp 必须在 IDE 中单独设置 include path:
 *   额外添加 "V5F/Ai/cardio" (在通用 include path 之前)
 */

#ifndef CARDIO_INFER_H
#define CARDIO_INFER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================
 * 心血管分类结果
 * ========================================================= */
typedef enum {
    CARDIO_NORMAL          = 0,
    CARDIO_TACHYCARDIA     = 1,
    CARDIO_BRADYCARDIA     = 2,
    CARDIO_ARRHYTHMIA_RISK = 3,
    CARDIO_UNKNOWN         = 0xFF,
} cardio_label_t;

typedef struct {
    cardio_label_t label;        /* 分类结果 */
    float          confidence;   /* 最高置信度 [0.0, 1.0] */
    float          scores[4];    /* 四类置信度: [arrhythmia_risk, bradycardia, normal, tachycardia] */
    const char    *label_str;    /* 类别字符串，用于打印 */
} cardio_result_t;

/* =========================================================
 * 主推理接口
 *
 * @brief  输入传感器原始值，输出心血管分类结果
 * @param  hr        心率 (bpm)
 * @param  spo2      血氧饱和度 (%)
 * @param  skin_temp 皮肤温度 (°C)，来自 GY-906
 * @param  pi        灌注指数 PI (%)，来自 MAX30102
 * @param  result    输出结果结构体
 * @return 0=推理成功, 非0=失败
 * ========================================================= */
int cardio_infer(float hr, float spo2, float skin_temp, float pi,
                 cardio_result_t *result);

#ifdef __cplusplus
}
#endif

#endif /* CARDIO_INFER_H */
