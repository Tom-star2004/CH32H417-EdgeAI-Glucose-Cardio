#include "si7021.h"
#include "debug.h"
#include "ch32h417.h"
#include <stdio.h>

#ifndef SI7021_LOG_ENABLE
#define SI7021_LOG_ENABLE 0U
#endif

#if SI7021_LOG_ENABLE
#define SI7021_LOG(...) printf(__VA_ARGS__)
#else
#define SI7021_LOG(...) do { } while (0)
#endif

#define SI7021_SCL_PORT          GPIOA
#define SI7021_SDA_PORT          GPIOA
#define SI7021_SCL_PIN           GPIO_Pin_4
#define SI7021_SDA_PIN           GPIO_Pin_5
#define SI7021_GPIO_RCC          RCC_HB2Periph_GPIOA

#define SI7021_HALF_US           20U
#define SI7021_ACK_TIMEOUT       1000U
#define SI7021_RESET_DELAY_MS    20U
#define SI7021_TEMP_CONV_DELAY_MS 20U
#define SI7021_RH_CONV_DELAY_MS  30U
#define SI7021_READ_RETRY_COUNT  20U

#define _SCL_H()   GPIO_SetBits(SI7021_SCL_PORT, SI7021_SCL_PIN)
#define _SCL_L()   GPIO_ResetBits(SI7021_SCL_PORT, SI7021_SCL_PIN)
#define _SDA_H()   GPIO_SetBits(SI7021_SDA_PORT, SI7021_SDA_PIN)
#define _SDA_L()   GPIO_ResetBits(SI7021_SDA_PORT, SI7021_SDA_PIN)
#define _SDA_R()   GPIO_ReadInputDataBit(SI7021_SDA_PORT, SI7021_SDA_PIN)
#define _DLY()     Delay_Us(SI7021_HALF_US)

static uint8_t s_si7021_ready = 0U;

static void _sda_out(void)
{
    GPIO_InitTypeDef g;

    g.GPIO_Pin   = SI7021_SDA_PIN;
    g.GPIO_Mode  = GPIO_Mode_Out_OD;
    g.GPIO_Speed = GPIO_Speed_High;
    GPIO_Init(SI7021_SDA_PORT, &g);
}

static void _sda_in(void)
{
    GPIO_InitTypeDef g;

    g.GPIO_Pin   = SI7021_SDA_PIN;
    g.GPIO_Mode  = GPIO_Mode_IPU;
    g.GPIO_Speed = GPIO_Speed_High;
    GPIO_Init(SI7021_SDA_PORT, &g);
}

static void _gpio_init(void)
{
    GPIO_InitTypeDef g;

    RCC_HB2PeriphClockCmd(SI7021_GPIO_RCC, ENABLE);

    g.GPIO_Pin   = SI7021_SCL_PIN;
    g.GPIO_Mode  = GPIO_Mode_Out_OD;
    g.GPIO_Speed = GPIO_Speed_High;
    GPIO_Init(SI7021_SCL_PORT, &g);

    g.GPIO_Pin   = SI7021_SDA_PIN;
    g.GPIO_Mode  = GPIO_Mode_Out_OD;
    g.GPIO_Speed = GPIO_Speed_High;
    GPIO_Init(SI7021_SDA_PORT, &g);

    _SCL_H();
    _SDA_H();
    _DLY();
}

static void _recover_bus(void)
{
    uint8_t i;

    _sda_out();
    _SDA_H();
    _SCL_H();
    _DLY();

    for (i = 0U; i < 9U; i++)
    {
        if (_SDA_R() == Bit_SET)
        {
            break;
        }

        _SCL_L();
        _DLY();
        _SCL_H();
        _DLY();
    }

    _SCL_L();
    _SDA_L();
    _DLY();
    _SCL_H();
    _DLY();
    _SDA_H();
    _DLY();
}

static void _iic_start(void)
{
    _sda_out();
    _SDA_H();
    _SCL_H();
    _DLY();
    _SDA_L();
    _DLY();
    _SCL_L();
    _DLY();
}

static void _iic_stop(void)
{
    _sda_out();
    _SCL_L();
    _SDA_L();
    _DLY();
    _SCL_H();
    _DLY();
    _SDA_H();
    _DLY();
}

static uint8_t _iic_wait_ack(void)
{
    uint32_t timeout = SI7021_ACK_TIMEOUT;

    _sda_in();
    _DLY();
    _SCL_H();
    _DLY();

    while (_SDA_R() == Bit_SET)
    {
        if (--timeout == 0U)
        {
            _SCL_L();
            _DLY();
            _sda_out();
            _iic_stop();
            return 1U;
        }
    }

    _SCL_L();
    _DLY();
    _sda_out();
    return 0U;
}

static uint8_t _iic_write_byte(uint8_t byte)
{
    uint8_t i;

    _sda_out();

    for (i = 0U; i < 8U; i++)
    {
        _SCL_L();
        _DLY();

        if ((byte & 0x80U) != 0U)
        {
            _SDA_H();
        }
        else
        {
            _SDA_L();
        }

        byte <<= 1U;
        _DLY();
        _SCL_H();
        _DLY();
        _SCL_L();
        _DLY();
    }

    return _iic_wait_ack();
}

static uint8_t _iic_read_byte(uint8_t ack)
{
    uint8_t i;
    uint8_t data = 0U;

    _sda_in();

    for (i = 0U; i < 8U; i++)
    {
        _SCL_L();
        _DLY();
        _SCL_H();
        _DLY();
        data <<= 1U;
        if (_SDA_R() == Bit_SET)
        {
            data |= 0x01U;
        }
        _SCL_L();
        _DLY();
    }

    _sda_out();
    _SCL_L();
    if (ack != 0U)
    {
        _SDA_L();
    }
    else
    {
        _SDA_H();
    }
    _DLY();
    _SCL_H();
    _DLY();
    _SCL_L();
    _DLY();
    _SDA_H();

    return data;
}

static uint8_t _probe_addr(uint8_t addr)
{
    uint8_t nack;

    _iic_start();
    nack = _iic_write_byte((uint8_t)((addr << 1U) & 0xFEU));
    _iic_stop();
    return nack;
}

static uint8_t _write_command(uint8_t cmd)
{
    _iic_start();

    if (_iic_write_byte((uint8_t)((SI7021_I2C_ADDR << 1U) & 0xFEU)) != 0U)
    {
        _iic_stop();
        return SI7021_ERR_IIC;
    }

    if (_iic_write_byte(cmd) != 0U)
    {
        _iic_stop();
        return SI7021_ERR_IIC;
    }

    _iic_stop();
    return SI7021_OK;
}

static uint8_t _read_single_byte_command(uint8_t cmd, uint8_t *value)
{
    if (value == 0)
    {
        return SI7021_ERR_PARAM;
    }

    _iic_start();

    if (_iic_write_byte((uint8_t)((SI7021_I2C_ADDR << 1U) & 0xFEU)) != 0U)
    {
        _iic_stop();
        return SI7021_ERR_IIC;
    }

    if (_iic_write_byte(cmd) != 0U)
    {
        _iic_stop();
        return SI7021_ERR_IIC;
    }

    _iic_start();

    if (_iic_write_byte((uint8_t)((SI7021_I2C_ADDR << 1U) | 0x01U)) != 0U)
    {
        _iic_stop();
        return SI7021_ERR_IIC;
    }

    *value = _iic_read_byte(0U);
    _iic_stop();
    return SI7021_OK;
}

static uint8_t _crc8(const uint8_t *data, uint8_t len)
{
    uint8_t crc = 0x00U;
    uint8_t i;
    uint8_t bit;

    if (data == 0)
    {
        return 0U;
    }

    for (i = 0U; i < len; i++)
    {
        crc ^= data[i];
        for (bit = 0U; bit < 8U; bit++)
        {
            if ((crc & 0x80U) != 0U)
            {
                crc = (uint8_t)((crc << 1U) ^ 0x31U);
            }
            else
            {
                crc <<= 1U;
            }
        }
    }

    return crc;
}

static uint8_t _read_measurement_raw(uint8_t cmd, uint32_t delay_ms, uint16_t *raw)
{
    uint8_t buf[3];
    uint8_t retry;
    uint8_t nack = 0U;

    if (raw == 0)
    {
        return SI7021_ERR_PARAM;
    }

    if (_write_command(cmd) != SI7021_OK)
    {
        return SI7021_ERR_IIC;
    }

    Delay_Ms(delay_ms);

    for (retry = 0U; retry < SI7021_READ_RETRY_COUNT; retry++)
    {
        _iic_start();
        nack = _iic_write_byte((uint8_t)((SI7021_I2C_ADDR << 1U) | 0x01U));
        if (nack == 0U)
        {
            break;
        }

        _iic_stop();
        Delay_Ms(1U);
    }

    if (retry >= SI7021_READ_RETRY_COUNT)
    {
        return SI7021_ERR_TIMEOUT;
    }

    buf[0] = _iic_read_byte(1U);
    buf[1] = _iic_read_byte(1U);
    buf[2] = _iic_read_byte(0U);
    _iic_stop();

    if (_crc8(buf, 2U) != buf[2])
    {
        return SI7021_ERR_CRC;
    }

    *raw = (uint16_t)(((uint16_t)buf[0] << 8U) | (uint16_t)buf[1]);
    *raw &= 0xFFFCU;
    return SI7021_OK;
}

static uint8_t _raw_to_temperature(uint16_t raw, float *temp_c)
{
    float temp;

    if (temp_c == 0)
    {
        return SI7021_ERR_PARAM;
    }

    temp = ((175.72f * (float)raw) / 65536.0f) - 46.85f;
    if (temp < -40.0f || temp > 125.0f)
    {
        return SI7021_ERR_RANGE;
    }

    *temp_c = temp;
    return SI7021_OK;
}

static uint8_t _raw_to_humidity(uint16_t raw, float *rh_pct)
{
    float rh;

    if (rh_pct == 0)
    {
        return SI7021_ERR_PARAM;
    }

    rh = ((125.0f * (float)raw) / 65536.0f) - 6.0f;
    if (rh < 0.0f)
    {
        rh = 0.0f;
    }
    else if (rh > 100.0f)
    {
        rh = 100.0f;
    }

    *rh_pct = rh;
    return SI7021_OK;
}

uint8_t si7021_soft_reset(void)
{
    uint8_t ret;

    ret = _write_command(SI7021_CMD_SOFT_RESET);
    if (ret != SI7021_OK)
    {
        s_si7021_ready = 0U;
        return ret;
    }

    Delay_Ms(SI7021_RESET_DELAY_MS);
    return SI7021_OK;
}

uint8_t si7021_read_user_reg1(uint8_t *value)
{
    return _read_single_byte_command(SI7021_CMD_READ_USER_REG1, value);
}

uint8_t si7021_check_id(void)
{
    uint8_t user_reg = 0U;
    uint8_t ret;

    ret = si7021_read_user_reg1(&user_reg);
    if (ret != SI7021_OK)
    {
        return ret;
    }

    SI7021_LOG("[SI7021] UserReg1=0x%02X\r\n", user_reg);
    return SI7021_OK;
}

uint8_t si7021_init(void)
{
    uint8_t ret;

    _gpio_init();
    _recover_bus();

    ret = si7021_soft_reset();
    if (ret != SI7021_OK)
    {
        s_si7021_ready = 0U;
        return ret;
    }

    ret = si7021_check_id();
    if (ret != SI7021_OK)
    {
        s_si7021_ready = 0U;
        return ret;
    }

    s_si7021_ready = 1U;
    return SI7021_OK;
}

uint8_t si7021_probe_ack(void)
{
    _gpio_init();
    _recover_bus();

    if (_probe_addr(SI7021_I2C_ADDR) == 0U)
    {
        return SI7021_OK;
    }

    return SI7021_ERR_IIC;
}

uint8_t si7021_read_temperature(float *temp_c)
{
    uint16_t raw = 0U;
    uint8_t ret;

    if (temp_c == 0)
    {
        return SI7021_ERR_PARAM;
    }

    if (s_si7021_ready == 0U)
    {
        ret = si7021_init();
        if (ret != SI7021_OK)
        {
            return ret;
        }
    }

    ret = _read_measurement_raw(SI7021_CMD_MEASURE_TEMP_NOHOLD,
                                SI7021_TEMP_CONV_DELAY_MS, &raw);
    if (ret != SI7021_OK)
    {
        s_si7021_ready = 0U;
        return ret;
    }

    return _raw_to_temperature(raw, temp_c);
}

uint8_t si7021_read_humidity(float *rh_pct)
{
    uint16_t raw = 0U;
    uint8_t ret;

    if (rh_pct == 0)
    {
        return SI7021_ERR_PARAM;
    }

    if (s_si7021_ready == 0U)
    {
        ret = si7021_init();
        if (ret != SI7021_OK)
        {
            return ret;
        }
    }

    ret = _read_measurement_raw(SI7021_CMD_MEASURE_RH_NOHOLD,
                                SI7021_RH_CONV_DELAY_MS, &raw);
    if (ret != SI7021_OK)
    {
        s_si7021_ready = 0U;
        return ret;
    }

    return _raw_to_humidity(raw, rh_pct);
}

uint8_t si7021_read_temperature_humidity(si7021_data_t *data)
{
    uint8_t ret;

    if (data == 0)
    {
        return SI7021_ERR_PARAM;
    }

    ret = si7021_read_temperature(&data->temperature_c);
    if (ret != SI7021_OK)
    {
        return ret;
    }

    ret = si7021_read_humidity(&data->humidity_rh);
    if (ret != SI7021_OK)
    {
        return ret;
    }

    return SI7021_OK;
}

uint8_t si7021_is_ready(void)
{
    return s_si7021_ready;
}

const char *si7021_err_to_str(uint8_t err)
{
    switch (err)
    {
        case SI7021_OK:            return "ok";
        case SI7021_ERR_IIC:       return "i2c_nack";
        case SI7021_ERR_TIMEOUT:   return "timeout";
        case SI7021_ERR_CRC:       return "crc";
        case SI7021_ERR_PARAM:     return "param";
        case SI7021_ERR_RANGE:     return "range";
        case SI7021_ERR_NOT_READY: return "not_ready";
        default:                   return "unknown";
    }
}

void si7021_scan_bus(void)
{
    uint8_t addr;
    uint8_t found = 0U;

    _gpio_init();
    _recover_bus();

    printf("[SI7021 SCAN] Scanning dedicated soft I2C bus PA4/PA5 (0x01~0x7E)...\r\n");

    for (addr = 0x01U; addr <= 0x7EU; addr++)
    {
        if (_probe_addr(addr) == 0U)
        {
            printf("[SI7021 SCAN] Found device at 0x%02X\r\n", addr);
            found++;
        }
    }

    if (found == 0U)
    {
        printf("[SI7021 SCAN] No devices found on PA4/PA5\r\n");
    }
    else
    {
        printf("[SI7021 SCAN] Total %u device(s)\r\n", (unsigned)found);
    }
}
