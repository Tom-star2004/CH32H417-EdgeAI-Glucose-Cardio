#ifndef GLUCOSE_MODEL_PACKAGE_H
#define GLUCOSE_MODEL_PACKAGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GLUCOSE_MODEL_PACKAGE_ABI_VERSION 0x00010000UL
#define GLUCOSE_MODEL_MAX_LAYERS          4U
#define GLUCOSE_MODEL_MAX_WIDTH           32U

typedef enum {
    GLUCOSE_ACT_NONE = 0U,
    GLUCOSE_ACT_RELU = 1U,
} glucose_activation_t;

typedef struct {
    uint16_t input_dim;
    uint16_t output_dim;
    uint8_t  activation;
    const float *weights;
    const float *biases;
} glucose_model_layer_t;

typedef struct {
    uint32_t abi_version;
    uint8_t  ready;
    const char *backend_name;
    const char *model_name;
    const char *model_version;
    uint8_t  input_dim;
    uint8_t  layer_count;
    const float *input_mean;
    const float *input_std;
    float output_mean;
    float output_std;
    float output_min;
    float output_max;
    const glucose_model_layer_t *layers;
} glucose_model_package_t;

extern const glucose_model_package_t g_glucose_model_package;

#ifdef __cplusplus
}
#endif

#endif
