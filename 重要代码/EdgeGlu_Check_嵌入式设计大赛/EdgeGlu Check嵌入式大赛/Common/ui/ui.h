#ifndef UI_H
#define UI_H

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#define UI_GLUCOSE_NORMAL_LOW_TENTHS   50
#define UI_GLUCOSE_NORMAL_HIGH_TENTHS  70

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UI_STATE_IDLE = 0,
    UI_STATE_PREPARING,
    UI_STATE_MEASURING,
    UI_STATE_RESULT_PENDING,
    UI_STATE_RESULT_REVEALED,
    UI_STATE_ERROR
} ui_state_t;

typedef struct {
    int glucose_tenths;
    int temperature_tenths;
    int humidity;
    int heart_rate;
    int blood_oxygen;
    int battery_percent;
    int glucose_progress;
    uint8_t glucose_valid;
    uint8_t glucose_revealed;
    uint8_t temperature_valid;
    uint8_t humidity_valid;
    uint8_t heart_rate_valid;
    uint8_t blood_oxygen_valid;
    uint8_t battery_valid;
} ui_measurement_t;

typedef void (*ui_glucose_revealed_cb_t)(int glucose_tenths, const ui_measurement_t *measurement);

void ui_init(void);
void ui_process(void);
void ui_touch_test_init(void);
void ui_touch_test_process(void);
void ui_show_home(void);
void ui_show_ai(void);

void ui_home_set_idle(void);
void ui_home_set_measuring(void);
void ui_update_sensor_data(int heart_rate, int spo2, float temperature, int humidity);
void ui_update_glucose_progress(int progress);

void ui_start_measurement(void);
void ui_update_glucose(int value_tenths);
void ui_update_temperature(int value_tenths);
void ui_update_humidity(int value);
void ui_update_heart_rate(int value);
void ui_update_blood_oxygen(int value);
void ui_update_battery(int value);
void ui_update_ai_advice(const char *text, int level);
void ui_set_glucose_revealed_callback(ui_glucose_revealed_cb_t cb);
void ui_measurement_ready(void);
bool ui_is_waiting_sensor(void);
bool ui_is_measuring(void);
bool ui_prepare_lock_elapsed(void);
bool ui_can_accept_glucose_result(void);
bool ui_consume_measurement_restart_request(void);

#ifdef __cplusplus
}
#endif

#endif /* UI_H */
