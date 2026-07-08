/*
 * jy906.c
 * GY-906 / MLX90614 红外测温驱动
 *
 * 当前实现优先按标准 MLX90614 协议访问:
 *   - 7bit 地址: 0x5A
 *   - 环境温度: 0x06 (TA)
 *   - 目标温度: 0x07 (TOBJ1)
 *   - 公式: temp_C = raw * 0.02 - 273.15
 *
 * 为兼容旧资料中出现的 0x7F 私有协议，保留回退逻辑。
 */

#include "jy906.h"
#include "debug.h"
#include "ch32h417.h"
#include <stdio.h>

#ifndef JY906_LOG_ENABLE
#define JY906_LOG_ENABLE 1U   /* 调试 GY-906 启动 WARN 期间打开，比赛前可改回 0 */
#endif

#ifndef JY906_LEGACY_RAW_DEBUG
#define JY906_LEGACY_RAW_DEBUG 0U
#endif

#if JY906_LOG_ENABLE
#define JY906_LOG(...) printf(__VA_ARGS__)
#else
#define JY906_LOG(...) do { } while (0)
#endif

#define JY906_SCL_PORT    GPIOB
#define JY906_SDA_PORT    GPIOB
#define JY906_SCL_PIN     GPIO_Pin_14
#define JY906_SDA_PIN     GPIO_Pin_15
#define JY906_GPIO_RCC    RCC_HB2Periph_GPIOB

#define JY906_HALF_US     20U
#define JY906_ACK_TIMEOUT 1000U

#define _SCL_H()   GPIO_SetBits(JY906_SCL_PORT,   JY906_SCL_PIN)
#define _SCL_L()   GPIO_ResetBits(JY906_SCL_PORT, JY906_SCL_PIN)
#define _SDA_H()   GPIO_SetBits(JY906_SDA_PORT,   JY906_SDA_PIN)
#define _SDA_L()   GPIO_ResetBits(JY906_SDA_PORT, JY906_SDA_PIN)
#define _SDA_R()   GPIO_ReadInputDataBit(JY906_SDA_PORT, JY906_SDA_PIN)
#define _DLY()     Delay_Us(JY906_HALF_US)

static JY906_Protocol_t s_proto = JY906_PROTO_UNKNOWN;
static uint8_t          s_legacy_powered = 0U;

static JY906_ErrCode_t _read_legacy_temp(float *temp_c);
static JY906_ErrCode_t _read_filtered_temp_once(uint8_t is_object, float *temp_c);
static JY906_ErrCode_t _read_filtered_temp(uint8_t is_object, float *temp_c);
static JY906_ErrCode_t _detect_any_protocol(void);
static JY906_ErrCode_t _legacy_prepare(uint8_t force_restart);
static JY906_ErrCode_t _legacy_trigger_measurement(void);
static void _try_autodetect(void);

static void _sda_out(void)
{
    GPIO_InitTypeDef g;
    g.GPIO_Pin   = JY906_SDA_PIN;
    g.GPIO_Mode  = GPIO_Mode_Out_OD;
    g.GPIO_Speed = GPIO_Speed_High;
    GPIO_Init(JY906_SDA_PORT, &g);
}

static void _sda_in(void)
{
    GPIO_InitTypeDef g;
    g.GPIO_Pin   = JY906_SDA_PIN;
    g.GPIO_Mode  = GPIO_Mode_IPU;
    g.GPIO_Speed = GPIO_Speed_High;
    GPIO_Init(JY906_SDA_PORT, &g);
}

static void _gpio_init(void)
{
    GPIO_InitTypeDef g;
    RCC_HB2PeriphClockCmd(JY906_GPIO_RCC, ENABLE);

    g.GPIO_Pin   = JY906_SCL_PIN;
    g.GPIO_Mode  = GPIO_Mode_Out_OD;
    g.GPIO_Speed = GPIO_Speed_High;
    GPIO_Init(JY906_SCL_PORT, &g);

    g.GPIO_Pin   = JY906_SDA_PIN;
    g.GPIO_Mode  = GPIO_Mode_Out_OD;
    g.GPIO_Speed = GPIO_Speed_High;
    GPIO_Init(JY906_SDA_PORT, &g);

    _SCL_H();
    _SDA_H();
    _DLY();
}

static void _iic_start(void)
{
    _sda_out();
    _SDA_H(); _SCL_H(); _DLY();
    _SDA_L(); _DLY();
    _SCL_L(); _DLY();
}

static void _iic_stop(void)
{
    _sda_out();
    _SCL_L(); _SDA_L(); _DLY();
    _SCL_H(); _DLY();
    _SDA_H(); _DLY();
}

static uint8_t _iic_wait_ack(void)
{
    uint32_t timeout = JY906_ACK_TIMEOUT;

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
        if (byte & 0x80U) { _SDA_H(); } else { _SDA_L(); }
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
    uint8_t i, dat = 0U;

    _sda_in();
    for (i = 0U; i < 8U; i++)
    {
        _SCL_L();
        _DLY();
        _SCL_H();
        _DLY();
        dat <<= 1U;
        if (_SDA_R() == Bit_SET) { dat |= 0x01U; }
        _SCL_L();
        _DLY();
    }

    _sda_out();
    _SCL_L();
    if (ack) { _SDA_L(); } else { _SDA_H(); }
    _DLY();
    _SCL_H();
    _DLY();
    _SCL_L();
    _DLY();
    _SDA_H();
    return dat;
}

static uint8_t _probe_addr(uint8_t addr)
{
    uint8_t nack;

    _iic_start();
    nack = _iic_write_byte((uint8_t)((addr << 1U) & 0xFEU));
    _iic_stop();

    return nack;
}

static uint8_t _read_reg_bytes(uint8_t addr, uint8_t reg, uint8_t *buf, uint8_t len)
{
    uint8_t i;

    if ((buf == 0) || (len == 0U)) { return 1U; }

    _iic_start();
    if (_iic_write_byte((uint8_t)((addr << 1U) & 0xFEU)))
    {
        _iic_stop();
        return 1U;
    }
    if (_iic_write_byte(reg))
    {
        _iic_stop();
        return 1U;
    }

    _iic_start();
    if (_iic_write_byte((uint8_t)((addr << 1U) | 0x01U)))
    {
        _iic_stop();
        return 1U;
    }

    for (i = 0U; i < len; i++)
    {
        buf[i] = _iic_read_byte((i + 1U < len) ? 1U : 0U);
    }

    _iic_stop();
    return 0U;
}

static uint8_t _write_reg_legacy(uint8_t reg, uint8_t data)
{
    _iic_start();
    if (_iic_write_byte((uint8_t)((JY906_LEGACY_ADDR << 1U) & 0xFEU)))
    {
        _iic_stop();
        return 1U;
    }
    if (_iic_write_byte(reg))
    {
        _iic_stop();
        return 1U;
    }
    if (_iic_write_byte(data))
    {
        _iic_stop();
        return 1U;
    }
    _iic_stop();
    return 0U;
}

static uint8_t _read_reg_legacy(uint8_t reg, uint8_t *out)
{
    if (out == 0) { return 1U; }

    _iic_start();
    if (_iic_write_byte((uint8_t)((JY906_LEGACY_ADDR << 1U) & 0xFEU)))
    {
        _iic_stop();
        return 1U;
    }
    if (_iic_write_byte(reg))
    {
        _iic_stop();
        return 1U;
    }
    _iic_stop();

    _iic_start();
    if (_iic_write_byte((uint8_t)((JY906_LEGACY_ADDR << 1U) | 0x01U)))
    {
        _iic_stop();
        return 1U;
    }

    *out = _iic_read_byte(0U);
    _iic_stop();
    return 0U;
}

static JY906_ErrCode_t _read_mlx_temp(uint8_t reg, float min_temp, float max_temp, float *temp_c)
{
    uint8_t data[3];
    uint16_t raw;
    float temp;

    if (temp_c == 0) { return JY906_ERR_I2C; }
    if (_read_reg_bytes(JY906_MLX90614_ADDR, reg, data, 3U))
    {
        return JY906_ERR_I2C;
    }

    raw = (uint16_t)data[0] | ((uint16_t)data[1] << 8);
    temp = (float)raw * 0.02f - 273.15f;

    if (temp < min_temp || temp > max_temp)
    {
        return JY906_ERR_RANGE;
    }

    *temp_c = temp;
    return JY906_OK;
}

static JY906_ErrCode_t _read_filtered_temp_once(uint8_t is_object, float *temp_c)
{
    if (s_proto == JY906_PROTO_MLX90614)
    {
        return _read_mlx_temp(is_object ? JY906_MLX90614_REG_TOBJ1 : JY906_MLX90614_REG_TA,
                              is_object ? -70.0f : -40.0f,
                              is_object ? 380.0f : 125.0f,
                              temp_c);
    }
    if (s_proto == JY906_PROTO_LEGACY)
    {
        return _read_legacy_temp(temp_c);
    }
    return JY906_ERR_I2C;
}

static JY906_ErrCode_t _read_filtered_temp(uint8_t is_object, float *temp_c)
{
    float samples[5];
    uint8_t count = 0U;
    uint8_t i, j;
    float t;

    if (temp_c == 0) { return JY906_ERR_I2C; }

    /* legacy 私有协议按单次读取处理。
     * 该模块在连续重复触发时读数会明显漂移，前面实测多次采样反而把温度抬高。 */
    if (s_proto == JY906_PROTO_LEGACY)
    {
        (void)is_object;
        return _read_legacy_temp(temp_c);
    }

    for (i = 0U; i < 5U; i++)
    {
        if (_read_filtered_temp_once(is_object, &t) == JY906_OK)
        {
            samples[count++] = t;
        }
        Delay_Ms(10);
    }

    if (count == 0U)
    {
        return JY906_ERR_I2C;
    }

    for (i = 0U; i < count; i++)
    {
        for (j = (uint8_t)(i + 1U); j < count; j++)
        {
            if (samples[j] < samples[i])
            {
                float tmp = samples[i];
                samples[i] = samples[j];
                samples[j] = tmp;
            }
        }
    }

    if (count >= 3U)
    {
        *temp_c = samples[count / 2U];
    }
    else
    {
        *temp_c = samples[0];
    }

    return JY906_OK;
}

static JY906_ErrCode_t _legacy_prepare(uint8_t force_restart)
{
    if (force_restart)
    {
        (void)_write_reg_legacy(JY906_LEGACY_REG_MODE, JY906_CMD_POWEROFF);
        Delay_Ms(10);
        s_legacy_powered = 0U;
    }

    if (!s_legacy_powered)
    {
        if (_write_reg_legacy(JY906_LEGACY_REG_MODE, JY906_CMD_POWERON))
        {
            return JY906_ERR_I2C;
        }
        Delay_Ms(force_restart ? 80U : 60U);
        s_legacy_powered = 1U;
    }

    return JY906_OK;
}

static JY906_ErrCode_t _legacy_trigger_measurement(void)
{
    /* 参照用户提供的 GY-906_激活.ino：
     * 每次读取前都重新写 0x30=0x08 激活一次，再等待数据稳定。 */
    if (_write_reg_legacy(JY906_LEGACY_REG_MODE, JY906_CMD_POWERON))
    {
        return JY906_ERR_I2C;
    }

    s_legacy_powered = 1U;
    Delay_Ms(50U);
    return JY906_OK;
}

static JY906_ErrCode_t _read_legacy_temp(float *temp_c)
{
    uint8_t retry;
#if JY906_LEGACY_RAW_DEBUG
    uint8_t dbg_b0 = 0U, dbg_b1 = 0U, dbg_b2 = 0U;
    int32_t dbg_raw = 0;
    float dbg_temp = 0.0f;
    uint8_t dbg_have_sample = 0U;
#endif

    if (temp_c == 0) { return JY906_ERR_I2C; }

    if (_legacy_prepare(0U) != JY906_OK)
    {
        return JY906_ERR_I2C;
    }

    for (retry = 0U; retry < 3U; retry++)
    {
        uint8_t b0 = 0U, b1 = 0U, b2 = 0U;
        int32_t raw;
        float temp;

        if (_legacy_trigger_measurement() != JY906_OK)
        {
            Delay_Ms(20U);
            continue;
        }

        if (_read_reg_legacy(JY906_LEGACY_REG_DATA0, &b0)) { Delay_Ms(20U); continue; }
        if (_read_reg_legacy(JY906_LEGACY_REG_DATA1, &b1)) { Delay_Ms(20U); continue; }
        if (_read_reg_legacy(JY906_LEGACY_REG_DATA2, &b2)) { Delay_Ms(20U); continue; }

        raw = ((int32_t)b0 << 16) | ((int32_t)b1 << 8) | (int32_t)b2;
        if (raw & 0x800000L) { raw |= (int32_t)0xFF000000L; }

        temp = (float)raw / 16383.0f;
        if (temp >= 10.0f && temp <= 55.0f)
        {
#if JY906_LEGACY_RAW_DEBUG
            if (!dbg_have_sample)
            {
                dbg_b0 = b0;
                dbg_b1 = b1;
                dbg_b2 = b2;
                dbg_raw = raw;
                dbg_temp = temp;
                dbg_have_sample = 1U;
            }
#endif
            *temp_c = temp;
#if JY906_LEGACY_RAW_DEBUG
            printf("[GY906-RAW] LEGACY b0=0x%02X b1=0x%02X b2=0x%02X raw=%ld temp=%.2fC\r\n",
                   dbg_b0, dbg_b1, dbg_b2, (long)dbg_raw, dbg_temp);
#endif
            return JY906_OK;
        }

        Delay_Ms(20U);
    }

#if JY906_LEGACY_RAW_DEBUG
    if (dbg_have_sample)
    {
        printf("[GY906-RAW] LEGACY unstable last-sample b0=0x%02X b1=0x%02X b2=0x%02X raw=%ld temp=%.2fC\r\n",
               dbg_b0, dbg_b1, dbg_b2, (long)dbg_raw, dbg_temp);
    }
    else
    {
        printf("[GY906-RAW] LEGACY no valid sample\r\n");
    }
#endif

    return JY906_ERR_RANGE;
}

static JY906_ErrCode_t _detect_mlx90614(void)
{
    float ambient = 0.0f;
    float object = 0.0f;
    JY906_ErrCode_t ret_a;
    JY906_ErrCode_t ret_o;

    if (_probe_addr(JY906_MLX90614_ADDR))
    {
        return JY906_ERR_I2C;
    }

    ret_a = _read_mlx_temp(JY906_MLX90614_REG_TA, -40.0f, 125.0f, &ambient);
    ret_o = _read_mlx_temp(JY906_MLX90614_REG_TOBJ1, -70.0f, 380.0f, &object);
    if (ret_a != JY906_OK || ret_o != JY906_OK)
    {
        return JY906_ERR_RANGE;
    }

    JY906_LOG("[GY906] MLX90614 detected: ambient=%.2fC object=%.2fC addr=0x%02X\r\n",
              ambient, object, (unsigned)JY906_MLX90614_ADDR);
    return JY906_OK;
}

static JY906_ErrCode_t _detect_legacy(void)
{
    float temp = 0.0f;
    uint8_t retry;

    for (retry = 0U; retry < 3U; retry++)
    {
        if (_legacy_prepare(1U) != JY906_OK)
        {
            Delay_Ms(50);
            continue;
        }

        if (_read_legacy_temp(&temp) == JY906_OK)
        {
            JY906_LOG("[GY906] Legacy protocol detected: temp=%.2fC addr=0x%02X\r\n",
                      temp, (unsigned)JY906_LEGACY_ADDR);
            return JY906_OK;
        }

        Delay_Ms(80);
    }

    return JY906_ERR_RANGE;
}

static JY906_ErrCode_t _detect_any_protocol(void)
{
    if (_detect_mlx90614() == JY906_OK)
    {
        s_proto = JY906_PROTO_MLX90614;
        return JY906_OK;
    }

    if (_detect_legacy() == JY906_OK)
    {
        s_proto = JY906_PROTO_LEGACY;
        return JY906_OK;
    }

    s_proto = JY906_PROTO_UNKNOWN;
    return JY906_ERR_I2C;
}

static void _try_autodetect(void)
{
    if (s_proto != JY906_PROTO_UNKNOWN)
    {
        return;
    }

    (void)_detect_any_protocol();
}

JY906_ErrCode_t jy906_init(void)
{
    uint8_t boot_retry;

    _gpio_init();
    s_proto = JY906_PROTO_UNKNOWN;
    s_legacy_powered = 0U;

    for (boot_retry = 0U; boot_retry < 3U; boot_retry++)
    {
        Delay_Ms((boot_retry == 0U) ? 20U : 80U);

        if (_detect_any_protocol() == JY906_OK)
        {
            return JY906_OK;
        }
    }

    JY906_LOG("[GY906] Init WARN: no supported device detected on PB14/PB15 during boot, runtime reads will retry\r\n");
    return JY906_ERR_I2C;
}

JY906_ErrCode_t jy906_read_object_temp(float *temp_c)
{
    _try_autodetect();
    return _read_filtered_temp(1U, temp_c);
}

JY906_ErrCode_t jy906_read_ambient_temp(float *temp_c)
{
    _try_autodetect();
    return _read_filtered_temp(0U, temp_c);
}

JY906_Protocol_t jy906_get_protocol(void)
{
    return s_proto;
}

uint8_t jy906_has_independent_ambient(void)
{
    return (s_proto == JY906_PROTO_MLX90614) ? 1U : 0U;
}

void jy906_scan_bus(void)
{
    uint8_t addr;
    uint8_t found = 0U;

    JY906_LOG("[GY906 SCAN] Scanning PB14/PB15 bus (0x01~0x7E)...\r\n");
    for (addr = 0x01U; addr <= 0x7EU; addr++)
    {
        if (_probe_addr(addr) == 0U)
        {
            JY906_LOG("[GY906 SCAN] Found device at 0x%02X\r\n", (unsigned)addr);
            found++;
        }
    }

    if (found == 0U)
    {
        JY906_LOG("[GY906 SCAN] No devices found on PB14/PB15\r\n");
    }
    else
    {
        JY906_LOG("[GY906 SCAN] Total %u device(s)\r\n", (unsigned)found);
    }
}
