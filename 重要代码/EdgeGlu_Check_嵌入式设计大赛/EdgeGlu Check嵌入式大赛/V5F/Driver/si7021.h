#ifndef __SI7021_H
#define __SI7021_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * SI7021 环境温湿度传感器软件 I2C 驱动
 * 当前使用独立软件 I2C，总线引脚固定为 PA4(SCL) / PA5(SDA)。
 * SI7021 默认 7bit 地址为 0x40。
 */

#define SI7021_I2C_ADDR                0x40U

#define SI7021_CMD_MEASURE_RH_HOLD     0xE5U
#define SI7021_CMD_MEASURE_TEMP_HOLD   0xE3U
#define SI7021_CMD_MEASURE_RH_NOHOLD   0xF5U
#define SI7021_CMD_MEASURE_TEMP_NOHOLD 0xF3U
#define SI7021_CMD_READ_TEMP_PREV_RH   0xE0U
#define SI7021_CMD_READ_USER_REG1      0xE7U
#define SI7021_CMD_WRITE_USER_REG1     0xE6U
#define SI7021_CMD_SOFT_RESET          0xFEU

typedef enum
{
    SI7021_OK            = 0x00U,
    SI7021_ERR_IIC       = 0x01U,
    SI7021_ERR_TIMEOUT   = 0x02U,
    SI7021_ERR_CRC       = 0x03U,
    SI7021_ERR_PARAM     = 0x04U,
    SI7021_ERR_RANGE     = 0x05U,
    SI7021_ERR_NOT_READY = 0x06U,
} SI7021_ErrCode_t;

typedef struct
{
    float temperature_c;
    float humidity_rh;
} si7021_data_t;

uint8_t si7021_init(void);
uint8_t si7021_probe_ack(void);
uint8_t si7021_soft_reset(void);
uint8_t si7021_check_id(void);
uint8_t si7021_read_user_reg1(uint8_t *value);
uint8_t si7021_read_temperature(float *temp_c);
uint8_t si7021_read_humidity(float *rh_pct);
uint8_t si7021_read_temperature_humidity(si7021_data_t *data);
uint8_t si7021_is_ready(void);
const char *si7021_err_to_str(uint8_t err);
void    si7021_scan_bus(void);

#ifdef __cplusplus
}
#endif

#endif
