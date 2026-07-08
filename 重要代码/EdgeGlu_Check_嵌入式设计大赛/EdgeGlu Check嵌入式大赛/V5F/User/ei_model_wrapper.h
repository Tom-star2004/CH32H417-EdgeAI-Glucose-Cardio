/* Legacy wrapper, not referenced by current build. */
/*
 * ei_model_wrapper.h
 * 功能：为 Edge Impulse C++ 模型提供 C 调用接口
 * 在 main.c 中 #include 此头文件即可使用
 */



#ifndef EI_MODEL_WRAPPER_H
#define EI_MODEL_WRAPPER_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>

/* ===== 预测结果结构体 ===== */
typedef struct {
    const char *label;   // 分类标签，例如 "normal", "abnormal"
    float       value;   // 预测值的概率 (0.0 ~ 1.0)
} ei_prediction_t;

/**
 * @brief  获取模型需要的特征数据长度
 * @return 返回 float 数组的长度，即 EI_CLASSIFIER_DSP_INPUT_FRAME_SIZE 的值
 */
uint32_t ei_get_feature_length(void);

/**
 * @brief  执行一次 AI 推理
 * @param  features         特征数据，长度必须 == ei_get_feature_length()
 * @param  results          预测结果，出参，大小至少为 EI_CLASSIFIER_LABEL_COUNT
 * @param  prediction_count 实际预测结果数
 * @return 0 表示成功，非 0 表示 Edge Impulse 错误码
 */
int ei_run_inference(float *features, ei_prediction_t *results, int *prediction_count);

/**
 * @brief  获取血糖检测模型需要的特征数据长度
 * @return 返回 float 数组的长度，即 EI_CLASSIFIER_DSP_INPUT_FRAME_SIZE 的值
 */
uint32_t ei_get_feature_length_glucose(void);

/**
 * @brief  执行一次血糖检测 AI 推理
 * @param  features         特征数据，长度必须 == ei_get_feature_length_glucose()
 * @param  glucose_value    血糖值，出参，单位：mmol/L
 * @return 0 表示成功，非 0 表示 Edge Impulse 错误码
 */
int ei_run_inference_glucose(float *features, float *glucose_value);

#ifdef __cplusplus
}
#endif

#endif /* EI_MODEL_WRAPPER_H */
