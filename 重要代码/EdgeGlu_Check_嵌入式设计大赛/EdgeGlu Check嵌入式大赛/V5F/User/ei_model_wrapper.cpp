/* Legacy wrapper, not referenced by current build. */
#include "ei_model_wrapper.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <cstddef>
#include <cstdlib>

/* Edge Impulse SDK */
#include "edge-impulse-sdk/classifier/ei_run_classifier.h"

/* 血糖检测模型 - 必须在ei_run_classifier.h之后包含，避免宏定义冲突 */
#include "model-parameters/model_variables_new.h"

extern unsigned long int uwtick;

/* ===== 1. Edge Impulse 平台接口函数 ===== */
void ei_printf(const char *format, ...) {
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
}

void ei_printf_float(float f) { printf("%f", (double)f); }

void *ei_malloc(size_t size) { return malloc(size); }
void *ei_calloc(size_t nmemb, size_t size) { return calloc(nmemb, size); }
void ei_free(void *ptr) { free(ptr); }

uint64_t ei_read_timer_us() { return (uint64_t)uwtick * 1000ULL; }
EI_IMPULSE_ERROR ei_run_impulse_check_canceled() { return EI_IMPULSE_OK; }

/* ===== 2. C++ 标准库相关 =====
 * 用 __attribute__((weak)) 定义，避免与 libstdc++_nano.a 重定义冲突:
 * 若库已提供强符号则用库的实现；若库缺少则用此存根兜底。
 */
namespace std {
    __attribute__((weak)) void __throw_bad_function_call() { while (1) {} }
    __attribute__((weak)) void __throw_length_error(char const*) { while (1) {} }
    __attribute__((weak)) void __throw_out_of_range_fmt(char const*, ...) { while (1) {} }
}

extern "C" {
    void _init(void) {}
    void _fini(void) {}
    void __gxx_personality_v0() {}
}

/* ===== 2.1 new/delete 重载 ===== */
void* operator new(std::size_t size) { return std::malloc(size); }
void* operator new[](std::size_t size) { return std::malloc(size); }

void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }

// sized delete - C++14
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

/* ===== 3. 特征数据处理 ===== */
static float *s_features_ptr = nullptr;

static int feature_get_data(size_t offset, size_t length, float *out_ptr) {
    if (s_features_ptr == nullptr) return -1;
    memcpy(out_ptr, s_features_ptr + offset, length * sizeof(float));
    return 0;
}

/* ===== 3.1 血糖检测模型特征数据处理 ===== */
static float *s_features_ptr_glucose = nullptr;

static int feature_get_data_glucose(size_t offset, size_t length, float *out_ptr) {
    if (s_features_ptr_glucose == nullptr) return -1;
    memcpy(out_ptr, s_features_ptr_glucose + offset, length * sizeof(float));
    return 0;
}

extern "C" uint32_t ei_get_feature_length(void) {
    return (uint32_t)EI_CLASSIFIER_DSP_INPUT_FRAME_SIZE;
}

extern "C" int ei_run_inference(float *features, ei_prediction_t *results, int *prediction_count) {
    s_features_ptr = features;

    signal_t signal;
    signal.total_length = EI_CLASSIFIER_DSP_INPUT_FRAME_SIZE;
    signal.get_data = &feature_get_data;

    ei_impulse_result_t result = { 0 };
    // 使用异常检测模型的impulse handle
    EI_IMPULSE_ERROR err = run_classifier(&impulse_handle_908652_1, &signal, &result, false);
    if (err != EI_IMPULSE_OK) return (int)err;

    *prediction_count = (int)EI_CLASSIFIER_LABEL_COUNT;
    for (int i = 0; i < EI_CLASSIFIER_LABEL_COUNT; i++) {
        results[i].label = result.classification[i].label;
        results[i].value = result.classification[i].value;
    }
    return 0;
}

extern "C" uint32_t ei_get_feature_length_glucose(void) {
    // 血糖模型的特征长度
    return 5; // 血糖模型有5个特征
}

extern "C" int ei_run_inference_glucose(float *features, float *glucose_value) {
    s_features_ptr_glucose = features;

    signal_t signal;
    signal.total_length = 5; // 血糖模型有5个特征
    signal.get_data = &feature_get_data_glucose;

    ei_impulse_result_t result = { 0 };
    // 使用血糖模型的impulse handle
    EI_IMPULSE_ERROR err = process_impulse(&impulse_handle_913890_1, &signal, &result, false);
    if (err != EI_IMPULSE_OK) return (int)err;

    // 血糖模型是回归模型，直接返回第一个输出值
    if (result.classification && result.classification[0].label != nullptr) {
        *glucose_value = result.classification[0].value;
    } else {
        *glucose_value = 0.0f;
    }

    return 0;
}
