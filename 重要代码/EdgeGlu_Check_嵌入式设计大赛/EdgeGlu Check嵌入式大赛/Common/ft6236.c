#include "ft6236.h"

#include <string.h>

#include "board_config.h"
#include "debug.h"

#define FT6236_REG_DEV_MODE         0x00U
#define FT6236_REG_TD_STATUS        0x02U
#define FT6236_REG_P1_XH            0x03U
#define FT6236_REG_ID_G_THGROUP     0x80U
#define FT6236_REG_ID_G_PERIODACT   0x88U
#define FT6236_TOUCH_THRESHOLD      16U
#define FT6236_TOUCH_PERIOD_ACTIVE  10U

static bool g_touch_ready = false;
static bool g_debug_enabled = false;

static uint16_t clamp_axis(uint16_t value, uint16_t limit)
{
    if(limit == 0U) {
        return 0U;
    }

    if(value >= limit) {
        return (uint16_t)(limit - 1U);
    }

    return value;
}

static void touch_scl_high(void)
{
    GPIO_SetBits(BOARD_TOUCH_SCL_PORT, BOARD_TOUCH_SCL_PIN);
}

static void touch_scl_low(void)
{
    GPIO_ResetBits(BOARD_TOUCH_SCL_PORT, BOARD_TOUCH_SCL_PIN);
}

static void touch_sda_high(void)
{
    GPIO_SetBits(BOARD_TOUCH_SDA_PORT, BOARD_TOUCH_SDA_PIN);
}

static void touch_sda_low(void)
{
    GPIO_ResetBits(BOARD_TOUCH_SDA_PORT, BOARD_TOUCH_SDA_PIN);
}

static bool touch_sda_read(void)
{
    return GPIO_ReadInputDataBit(BOARD_TOUCH_SDA_PORT, BOARD_TOUCH_SDA_PIN) != 0U;
}

static bool touch_scl_read(void)
{
    return GPIO_ReadInputDataBit(BOARD_TOUCH_SCL_PORT, BOARD_TOUCH_SCL_PIN) != 0U;
}

static bool touch_int_read(void)
{
    return GPIO_ReadInputDataBit(BOARD_TOUCH_INT_PORT, BOARD_TOUCH_INT_PIN) != 0U;
}

static bool touch_rst_read(void)
{
    return GPIO_ReadInputDataBit(BOARD_TOUCH_RST_PORT, BOARD_TOUCH_RST_PIN) != 0U;
}

static void touch_sda_input(void)
{
    GPIO_InitTypeDef gpio_init = {0};

    gpio_init.GPIO_Pin = BOARD_TOUCH_SDA_PIN;
    gpio_init.GPIO_Speed = GPIO_Speed_Very_High;
    gpio_init.GPIO_Mode = GPIO_Mode_IPU;
    GPIO_Init(BOARD_TOUCH_SDA_PORT, &gpio_init);
}

static void touch_sda_output(void)
{
    GPIO_InitTypeDef gpio_init = {0};

    gpio_init.GPIO_Pin = BOARD_TOUCH_SDA_PIN;
    gpio_init.GPIO_Speed = GPIO_Speed_Very_High;
    gpio_init.GPIO_Mode = GPIO_Mode_Out_OD;
    GPIO_Init(BOARD_TOUCH_SDA_PORT, &gpio_init);
    touch_sda_high();
}

static void soft_i2c_delay(void)
{
    Delay_Us(BOARD_TOUCH_I2C_DELAY_US);
}

static void soft_i2c_start(void)
{
    touch_sda_output();
    touch_sda_high();
    touch_scl_high();
    soft_i2c_delay();
    touch_sda_low();
    soft_i2c_delay();
    touch_scl_low();
}

static void soft_i2c_stop(void)
{
    touch_sda_output();
    touch_scl_low();
    touch_sda_low();
    soft_i2c_delay();
    touch_scl_high();
    soft_i2c_delay();
    touch_sda_high();
    soft_i2c_delay();
}

static void soft_i2c_write_bit(bool high)
{
    touch_sda_output();
    if(high) {
        touch_sda_high();
    }
    else {
        touch_sda_low();
    }
    soft_i2c_delay();
    touch_scl_high();
    soft_i2c_delay();
    touch_scl_low();
}

static bool soft_i2c_read_bit(void)
{
    bool bit_value;

    touch_sda_input();
    soft_i2c_delay();
    touch_scl_high();
    soft_i2c_delay();
    bit_value = touch_sda_read();
    touch_scl_low();
    return bit_value;
}

static bool soft_i2c_write_byte(uint8_t value)
{
    uint8_t bit_index;

    for(bit_index = 0; bit_index < 8U; bit_index++) {
        soft_i2c_write_bit((value & 0x80U) != 0U);
        value <<= 1;
    }

    return !soft_i2c_read_bit();
}

static uint8_t soft_i2c_read_byte(bool ack)
{
    uint8_t bit_index;
    uint8_t value = 0;

    for(bit_index = 0; bit_index < 8U; bit_index++) {
        value <<= 1;
        if(soft_i2c_read_bit()) {
            value |= 0x01U;
        }
    }

    soft_i2c_write_bit(!ack);
    return value;
}

static bool ft6236_write_reg(uint8_t reg, uint8_t value)
{
    bool ok;

    soft_i2c_start();
    ok = soft_i2c_write_byte((BOARD_TOUCH_ADDR_7BIT << 1) | 0x00U);
    ok = ok && soft_i2c_write_byte(reg);
    ok = ok && soft_i2c_write_byte(value);
    soft_i2c_stop();

    return ok;
}

static bool ft6236_read_regs(uint8_t reg, uint8_t * data, uint8_t len)
{
    uint8_t i;

    soft_i2c_start();
    if(!soft_i2c_write_byte((BOARD_TOUCH_ADDR_7BIT << 1) | 0x00U)) {
        soft_i2c_stop();
        return false;
    }

    if(!soft_i2c_write_byte(reg)) {
        soft_i2c_stop();
        return false;
    }

    soft_i2c_start();
    if(!soft_i2c_write_byte((BOARD_TOUCH_ADDR_7BIT << 1) | 0x01U)) {
        soft_i2c_stop();
        return false;
    }

    for(i = 0; i < len; i++) {
        data[i] = soft_i2c_read_byte(i + 1U < len);
    }

    soft_i2c_stop();
    return true;
}

static void ft6236_gpio_init(void)
{
    GPIO_InitTypeDef gpio_init = {0};

    RCC_HB2PeriphClockCmd(BOARD_TOUCH_GPIO_RCC, ENABLE);

    gpio_init.GPIO_Pin = BOARD_TOUCH_SCL_PIN;
    gpio_init.GPIO_Speed = GPIO_Speed_Very_High;
    gpio_init.GPIO_Mode = GPIO_Mode_Out_OD;
    GPIO_Init(BOARD_TOUCH_SCL_PORT, &gpio_init);

    touch_sda_output();

    gpio_init.GPIO_Pin = BOARD_TOUCH_RST_PIN;
    gpio_init.GPIO_Mode = GPIO_Mode_Out_PP;
    GPIO_Init(BOARD_TOUCH_RST_PORT, &gpio_init);

    gpio_init.GPIO_Pin = BOARD_TOUCH_INT_PIN;
    gpio_init.GPIO_Mode = GPIO_Mode_IPU;
    GPIO_Init(BOARD_TOUCH_INT_PORT, &gpio_init);

    touch_scl_high();
    touch_sda_high();
    GPIO_SetBits(BOARD_TOUCH_RST_PORT, BOARD_TOUCH_RST_PIN);
}

bool ft6236_init(void)
{
    bool ok = true;

    ft6236_gpio_init();

    GPIO_ResetBits(BOARD_TOUCH_RST_PORT, BOARD_TOUCH_RST_PIN);
    Delay_Ms(50);
    GPIO_SetBits(BOARD_TOUCH_RST_PORT, BOARD_TOUCH_RST_PIN);
    Delay_Ms(100);

    ok = ok && ft6236_write_reg(FT6236_REG_DEV_MODE, 0x00U);
    ok = ok && ft6236_write_reg(FT6236_REG_ID_G_THGROUP, FT6236_TOUCH_THRESHOLD);
    ok = ok && ft6236_write_reg(FT6236_REG_ID_G_PERIODACT, FT6236_TOUCH_PERIOD_ACTIVE);

    g_touch_ready = ok;
    if(g_debug_enabled) {
        printf("[FT6236] init dev=0x%02X thgroup=%u period=%u ok=%u\r\n",
               (unsigned)FT6236_REG_DEV_MODE,
               (unsigned)FT6236_TOUCH_THRESHOLD,
               (unsigned)FT6236_TOUCH_PERIOD_ACTIVE,
               g_touch_ready ? 1U : 0U);
    }
    return g_touch_ready;
}

void ft6236_set_debug(bool enabled)
{
    g_debug_enabled = enabled;
}

void ft6236_diag_gpio(ft6236_diag_t * diag)
{
    if(diag == 0) {
        return;
    }

    diag->scl_level = touch_scl_read() ? 1U : 0U;
    diag->sda_level = touch_sda_read() ? 1U : 0U;
    diag->int_level = touch_int_read() ? 1U : 0U;
    diag->rst_level = touch_rst_read() ? 1U : 0U;
}

bool ft6236_diag_read(ft6236_point_t * point, ft6236_diag_t * diag)
{
    uint8_t touch_count;
    uint8_t buf[4];
    uint16_t raw_x;
    uint16_t raw_y;
    uint16_t mapped_x;
    uint16_t mapped_y;
    uint8_t event_flag;

    if(point == 0) {
        return false;
    }

    point->pressed = false;
    point->x = 0U;
    point->y = 0U;

    if(diag != 0) {
        memset(diag, 0, sizeof(*diag));
        diag->ready = g_touch_ready;
        ft6236_diag_gpio(diag);
    }

    if(!g_touch_ready) {
        return false;
    }

    if(!ft6236_read_regs(FT6236_REG_TD_STATUS, &touch_count, 1U)) {
        return false;
    }

    if(diag != 0) {
        diag->td_ok = true;
        diag->td_status_raw = touch_count;
    }

    touch_count &= 0x0FU;
    if(diag != 0) {
        diag->touch_count = touch_count;
    }

    if(touch_count == 0U) {
        return false;
    }

    if(!ft6236_read_regs(FT6236_REG_P1_XH, buf, sizeof(buf))) {
        return false;
    }

    if(diag != 0) {
        diag->xy_ok = true;
        memcpy(diag->p1, buf, sizeof(diag->p1));
    }

    event_flag = buf[0] & 0xC0U;
    if(diag != 0) {
        diag->event_flag = event_flag;
    }
    if(event_flag == 0xC0U) {
        return false;
    }

    raw_x = (uint16_t)(((uint16_t)(buf[0] & 0x0FU) << 8) | buf[1]);
    raw_y = (uint16_t)(((uint16_t)(buf[2] & 0x0FU) << 8) | buf[3]);
    if(diag != 0) {
        diag->raw_x = raw_x;
        diag->raw_y = raw_y;
    }

    mapped_x = raw_x;
    mapped_y = raw_y;

#if BOARD_TOUCH_SWAP_XY
    {
        uint16_t tmp = mapped_x;
        mapped_x = mapped_y;
        mapped_y = tmp;
    }
#endif

    mapped_x = clamp_axis(mapped_x, BOARD_LCD_HOR_RES);
    mapped_y = clamp_axis(mapped_y, BOARD_LCD_VER_RES);

#if BOARD_TOUCH_MIRROR_X
    mapped_x = (uint16_t)(BOARD_LCD_HOR_RES - 1U - mapped_x);
#endif

#if BOARD_TOUCH_MIRROR_Y
    mapped_y = (uint16_t)(BOARD_LCD_VER_RES - 1U - mapped_y);
#endif

    point->pressed = true;
    point->x = mapped_x;
    point->y = mapped_y;

    if(diag != 0) {
        diag->pressed = true;
        diag->mapped_x = mapped_x;
        diag->mapped_y = mapped_y;
        ft6236_diag_gpio(diag);
    }

    return true;
}

bool ft6236_read(ft6236_point_t * point)
{
    return ft6236_diag_read(point, 0);
}
