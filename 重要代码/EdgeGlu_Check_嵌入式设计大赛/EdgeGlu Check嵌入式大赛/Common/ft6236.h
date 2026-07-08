#ifndef FT6236_H
#define FT6236_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool pressed;
    uint16_t x;
    uint16_t y;
} ft6236_point_t;

typedef struct {
    bool ready;
    bool td_ok;
    bool xy_ok;
    bool pressed;
    uint8_t td_status_raw;
    uint8_t touch_count;
    uint8_t p1[4];
    uint8_t event_flag;
    uint16_t raw_x;
    uint16_t raw_y;
    uint16_t mapped_x;
    uint16_t mapped_y;
    uint8_t scl_level;
    uint8_t sda_level;
    uint8_t int_level;
    uint8_t rst_level;
} ft6236_diag_t;

void ft6236_set_debug(bool enabled);
bool ft6236_init(void);
bool ft6236_read(ft6236_point_t * point);
bool ft6236_diag_read(ft6236_point_t * point, ft6236_diag_t * diag);
void ft6236_diag_gpio(ft6236_diag_t * diag);

#endif
