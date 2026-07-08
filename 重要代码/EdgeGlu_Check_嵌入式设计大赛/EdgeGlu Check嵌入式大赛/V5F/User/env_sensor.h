#ifndef ENV_SENSOR_H
#define ENV_SENSOR_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float ambient_temp_c;
    float ambient_rh_pct;
    float delta_t_c;
    float vpd_kpa;
    uint8_t ready;
} env_sensor_sample_t;

uint8_t env_sensor_init(void);
uint8_t env_sensor_probe_ack(void);
uint8_t env_sensor_read(env_sensor_sample_t *sample);
uint8_t env_sensor_is_ready(void);
uint8_t env_sensor_last_error(void);
const char *env_sensor_last_error_str(void);
void env_sensor_scan_bus(void);

#ifdef __cplusplus
}
#endif

#endif
