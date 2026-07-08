#ifndef GLUCOSE_INFER_H
#define GLUCOSE_INFER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GLUCOSE_MODEL_FEATURE_DIM 6U

typedef struct {
    float r_red_ir;
    float pi_red;
    float pi_ir;
    float hr_bpm;
    float delta_t;
    float vpd_kpa;
} glucose_feature_vector_t;

typedef enum {
    GLUCOSE_INFER_OK                    = 0,
    GLUCOSE_INFER_ERR_PARAM            = 1,
    GLUCOSE_INFER_ERR_MODEL_NOT_READY  = 2,
    GLUCOSE_INFER_ERR_MODEL_INVALID    = 3,
    GLUCOSE_INFER_ERR_MODEL_UNSUPPORTED = 4,
} glucose_infer_status_t;

int glucose_infer_nn(const glucose_feature_vector_t *features, float *glucose_out);

const char *glucose_infer_backend_name(void);
const char *glucose_infer_model_name(void);
const char *glucose_infer_model_version(void);
uint8_t glucose_infer_model_is_ready(void);

#ifdef __cplusplus
}
#endif

#endif
