#include "env_sensor.h"
#include "si7021.h"
#include <string.h>

static env_sensor_sample_t s_last_sample;
static uint8_t s_sample_ready = 0U;
static uint8_t s_last_error = SI7021_ERR_NOT_READY;

static void env_sensor_clear_sample(env_sensor_sample_t *sample)
{
    if (sample == 0)
    {
        return;
    }

    sample->ambient_temp_c = 0.0f;
    sample->ambient_rh_pct = 0.0f;
    sample->delta_t_c      = 0.0f;
    sample->vpd_kpa        = 0.0f;
    sample->ready          = 0U;
}

uint8_t env_sensor_init(void)
{
    si7021_data_t data;

    memset(&s_last_sample, 0, sizeof(s_last_sample));
    s_sample_ready = 0U;
    s_last_error = SI7021_ERR_NOT_READY;

    s_last_error = si7021_init();
    if (s_last_error != SI7021_OK)
    {
        return s_last_error;
    }

    s_last_error = si7021_read_temperature_humidity(&data);
    if (s_last_error != SI7021_OK)
    {
        return s_last_error;
    }

    s_last_sample.ambient_temp_c = data.temperature_c;
    s_last_sample.ambient_rh_pct = data.humidity_rh;
    s_last_sample.delta_t_c      = 0.0f;
    s_last_sample.vpd_kpa        = 0.0f;
    s_last_sample.ready          = 1U;
    s_sample_ready               = 1U;
    s_last_error                 = SI7021_OK;
    return SI7021_OK;
}

uint8_t env_sensor_probe_ack(void)
{
    return si7021_probe_ack();
}

uint8_t env_sensor_read(env_sensor_sample_t *sample)
{
    si7021_data_t data;

    if (sample == 0)
    {
        return 0U;
    }

    env_sensor_clear_sample(sample);

    s_last_error = si7021_read_temperature_humidity(&data);
    if (s_last_error == SI7021_OK)
    {
        s_last_sample.ambient_temp_c = data.temperature_c;
        s_last_sample.ambient_rh_pct = data.humidity_rh;
        s_last_sample.delta_t_c      = 0.0f;
        s_last_sample.vpd_kpa        = 0.0f;
        s_last_sample.ready          = 1U;
        s_sample_ready               = 1U;
    }

    if (!s_sample_ready)
    {
        return 0U;
    }

    *sample = s_last_sample;
    return 1U;
}

uint8_t env_sensor_is_ready(void)
{
    return s_sample_ready;
}

uint8_t env_sensor_last_error(void)
{
    return s_last_error;
}

const char *env_sensor_last_error_str(void)
{
    return si7021_err_to_str(s_last_error);
}

void env_sensor_scan_bus(void)
{
    si7021_scan_bus();
}
