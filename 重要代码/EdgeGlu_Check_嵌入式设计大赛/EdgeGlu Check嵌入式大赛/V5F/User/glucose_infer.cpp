#include "glucose_infer.h"
#include "glucose_model_package.h"

#include <stdio.h>

static float clampf_local(float v, float lo, float hi)
{
    return (v < lo) ? lo : (v > hi) ? hi : v;
}

static float apply_activation(uint8_t activation, float v)
{
    if (activation == GLUCOSE_ACT_RELU)
        return (v > 0.0f) ? v : 0.0f;
    return v;
}

static void fill_feature_array(const glucose_feature_vector_t *features,
                               float values[GLUCOSE_MODEL_FEATURE_DIM])
{
    values[0] = features->r_red_ir;
    values[1] = features->pi_red;
    values[2] = features->pi_ir;
    values[3] = features->hr_bpm;
    values[4] = features->delta_t;
    values[5] = features->vpd_kpa;
}

static int validate_model_package(const glucose_model_package_t *pkg)
{
    if (pkg == NULL)
        return GLUCOSE_INFER_ERR_MODEL_INVALID;
    if (!pkg->ready)
        return GLUCOSE_INFER_ERR_MODEL_NOT_READY;
    if (pkg->abi_version != GLUCOSE_MODEL_PACKAGE_ABI_VERSION)
        return GLUCOSE_INFER_ERR_MODEL_UNSUPPORTED;
    if (pkg->input_dim != GLUCOSE_MODEL_FEATURE_DIM)
        return GLUCOSE_INFER_ERR_MODEL_UNSUPPORTED;
    if (pkg->layer_count == 0U || pkg->layer_count > GLUCOSE_MODEL_MAX_LAYERS)
        return GLUCOSE_INFER_ERR_MODEL_INVALID;
    if (pkg->input_mean == NULL || pkg->input_std == NULL || pkg->layers == NULL)
        return GLUCOSE_INFER_ERR_MODEL_INVALID;

    for (uint8_t i = 0U; i < pkg->layer_count; i++)
    {
        const glucose_model_layer_t *layer = &pkg->layers[i];
        if (layer->weights == NULL || layer->biases == NULL)
            return GLUCOSE_INFER_ERR_MODEL_INVALID;
        if (layer->output_dim == 0U || layer->output_dim > GLUCOSE_MODEL_MAX_WIDTH)
            return GLUCOSE_INFER_ERR_MODEL_UNSUPPORTED;
    }

    return GLUCOSE_INFER_OK;
}

static int run_model(const glucose_model_package_t *pkg,
                     const float features[GLUCOSE_MODEL_FEATURE_DIM],
                     float *glucose_out)
{
    float normalized[GLUCOSE_MODEL_FEATURE_DIM];
    float buffer_a[GLUCOSE_MODEL_MAX_WIDTH];
    float buffer_b[GLUCOSE_MODEL_MAX_WIDTH];
    const float *src = normalized;
    float *dst = buffer_a;
    uint16_t src_dim = pkg->input_dim;

    for (uint8_t i = 0U; i < pkg->input_dim; i++)
    {
        float std = pkg->input_std[i];
        if (std < 1e-6f && std > -1e-6f)
            std = 1.0f;
        normalized[i] = (features[i] - pkg->input_mean[i]) / std;
    }

    for (uint8_t layer_idx = 0U; layer_idx < pkg->layer_count; layer_idx++)
    {
        const glucose_model_layer_t *layer = &pkg->layers[layer_idx];
        if (layer->input_dim != src_dim)
            return GLUCOSE_INFER_ERR_MODEL_INVALID;

        for (uint16_t out_idx = 0U; out_idx < layer->output_dim; out_idx++)
        {
            float acc = layer->biases[out_idx];
            const float *weight_row = &layer->weights[(uint32_t)out_idx * layer->input_dim];

            for (uint16_t in_idx = 0U; in_idx < layer->input_dim; in_idx++)
                acc += weight_row[in_idx] * src[in_idx];

            dst[out_idx] = apply_activation(layer->activation, acc);
        }

        src = dst;
        src_dim = layer->output_dim;
        dst = (dst == buffer_a) ? buffer_b : buffer_a;
    }

    if (src_dim != 1U)
        return GLUCOSE_INFER_ERR_MODEL_UNSUPPORTED;

    {
        float output_std = pkg->output_std;
        float model_output = src[0];

        if (output_std < 1e-6f && output_std > -1e-6f)
            output_std = 1.0f;

        model_output = model_output * output_std + pkg->output_mean;
        model_output = clampf_local(model_output, pkg->output_min, pkg->output_max);
        *glucose_out = model_output;
    }

    return GLUCOSE_INFER_OK;
}

extern "C" const char *glucose_infer_backend_name(void)
{
    return (g_glucose_model_package.backend_name != NULL) ?
        g_glucose_model_package.backend_name : "unknown";
}

extern "C" const char *glucose_infer_model_name(void)
{
    return (g_glucose_model_package.model_name != NULL) ?
        g_glucose_model_package.model_name : "unknown";
}

extern "C" const char *glucose_infer_model_version(void)
{
    return (g_glucose_model_package.model_version != NULL) ?
        g_glucose_model_package.model_version : "unknown";
}

extern "C" uint8_t glucose_infer_model_is_ready(void)
{
    return g_glucose_model_package.ready;
}

extern "C" int glucose_infer_nn(const glucose_feature_vector_t *features, float *glucose_out)
{
    float raw_features[GLUCOSE_MODEL_FEATURE_DIM];
    int status;

    if (features == NULL || glucose_out == NULL)
        return GLUCOSE_INFER_ERR_PARAM;

    *glucose_out = 0.0f;

    status = validate_model_package(&g_glucose_model_package);
    if (status != GLUCOSE_INFER_OK)
        return status;

    fill_feature_array(features, raw_features);

    status = run_model(&g_glucose_model_package, raw_features, glucose_out);
    if (status != GLUCOSE_INFER_OK)
        return status;

    printf("[GLUCOSE NN] %s/%s | R=%.3f PIred=%.3f PIir=%.3f HR=%.1fbpm dT=%.2f VPD=%.3f"
           " => Glucose=%.2f mmol/L\r\n",
           glucose_infer_backend_name(),
           glucose_infer_model_version(),
           features->r_red_ir,
           features->pi_red,
           features->pi_ir,
           features->hr_bpm,
           features->delta_t,
           features->vpd_kpa,
           *glucose_out);

    return GLUCOSE_INFER_OK;
}
