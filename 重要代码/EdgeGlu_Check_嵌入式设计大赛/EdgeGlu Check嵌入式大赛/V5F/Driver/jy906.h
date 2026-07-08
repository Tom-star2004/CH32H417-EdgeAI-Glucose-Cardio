/*
 * jy906.h
 * GY-906 / MLX90614 红外测温驱动
 *
 * 说明:
 * 1. GY-906 常见板载芯片是 MLX90614，标准 7bit I2C 地址为 0x5A。
 * 2. 当前工程早期曾按 0x7F/0x30/0x10~0x12 的私有协议实现驱动，
 *    这会导致标准 GY-906 只能读到错误数据或退化成环境温度。
 * 3. 为兼容旧板卡，本驱动优先探测标准 MLX90614，再回退到旧私有协议。
 *
 * 接口:
 *   SCL2 = PB14
 *   SDA2 = PB15
 */

#ifndef JY906_H
#define JY906_H

#include <stdint.h>

/* =========================================================
 * 标准 MLX90614 协议
 * ========================================================= */
#define JY906_MLX90614_ADDR      0x5AU
#define JY906_MLX90614_REG_TA    0x06U
#define JY906_MLX90614_REG_TOBJ1 0x07U

/* =========================================================
 * 兼容旧私有协议
 * ========================================================= */
#define JY906_LEGACY_ADDR        0x7FU
#define JY906_LEGACY_REG_MODE    0x30U
#define JY906_LEGACY_REG_DATA0   0x10U
#define JY906_LEGACY_REG_DATA1   0x11U
#define JY906_LEGACY_REG_DATA2   0x12U
#define JY906_CMD_POWEROFF       0x00U
#define JY906_CMD_POWERON        0x08U

typedef enum {
    JY906_OK            = 0x00U,
    JY906_ERR_I2C       = 0x01U,
    JY906_ERR_RANGE     = 0x03U,
} JY906_ErrCode_t;

typedef enum {
    JY906_PROTO_UNKNOWN = 0,
    JY906_PROTO_MLX90614,
    JY906_PROTO_LEGACY,
} JY906_Protocol_t;

JY906_ErrCode_t jy906_init(void);
JY906_ErrCode_t jy906_read_object_temp(float *temp_c);
JY906_ErrCode_t jy906_read_ambient_temp(float *temp_c);
JY906_Protocol_t jy906_get_protocol(void);
uint8_t          jy906_has_independent_ambient(void);
void            jy906_scan_bus(void);

#endif /* JY906_H */
