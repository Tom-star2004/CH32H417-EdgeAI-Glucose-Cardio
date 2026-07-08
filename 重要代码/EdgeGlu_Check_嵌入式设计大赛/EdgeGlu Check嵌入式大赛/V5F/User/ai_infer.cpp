#include "cardio_infer.h"

#include <stdio.h>
#include <string.h>

#include "edge-impulse-sdk/classifier/ei_run_classifier.h"

static float s_cardio_features[4];

static int cardio_get_signal(size_t offset, size_t length, float *out_ptr)
{
    for (size_t i = 0; i < length; i++)
        out_ptr[i] = s_cardio_features[offset + i];
    return EIDSP_OK;
}

extern "C" int cardio_infer(float hr, float spo2, float skin_temp, float pi,
                             cardio_result_t *result)
{
    if (result == NULL) return -1;

    memset(result, 0, sizeof(cardio_result_t));
    result->label     = CARDIO_UNKNOWN;
    result->label_str = "unknown";

    s_cardio_features[0] = hr;
    s_cardio_features[1] = spo2;
    s_cardio_features[2] = skin_temp;
    s_cardio_features[3] = pi;

    signal_t signal;
    signal.total_length = 4;
    signal.get_data     = &cardio_get_signal;

    ei_impulse_result_t ei_result = { 0 };
    EI_IMPULSE_ERROR err = run_classifier(&impulse_handle_929764_1,
                                          &signal, &ei_result, false);
    if (err != EI_IMPULSE_OK)
    {
        printf("[CARDIO] run_classifier failed (%d)\r\n", (int)err);
        return (int)err;
    }

    {
        float max_val = -1.0f;
        int max_idx = 0;

        for (int i = 0; i < 4; i++)
        {
            float value = ei_result.classification[i].value;
            result->scores[i] = value;
            if (value > max_val)
            {
                max_val = value;
                max_idx = i;
            }
        }

        result->confidence = max_val;

        switch (max_idx)
        {
            case 0:
                result->label = CARDIO_ARRHYTHMIA_RISK;
                result->label_str = "arrhythmia_risk";
                break;
            case 1:
                result->label = CARDIO_BRADYCARDIA;
                result->label_str = "bradycardia";
                break;
            case 2:
                result->label = CARDIO_NORMAL;
                result->label_str = "normal";
                break;
            case 3:
                result->label = CARDIO_TACHYCARDIA;
                result->label_str = "tachycardia";
                break;
            default:
                result->label = CARDIO_UNKNOWN;
                result->label_str = "unknown";
                break;
        }
    }

    printf("[CARDIO] HR=%.0f SpO2=%.1f Temp=%.1f PI=%.2f => %s (%.2f%%)\r\n"
           "         [arr=%.2f brad=%.2f norm=%.2f tach=%.2f]\r\n",
           hr, spo2, skin_temp, pi,
           result->label_str, result->confidence * 100.0f,
           result->scores[0], result->scores[1],
           result->scores[2], result->scores[3]);

    return 0;
}
