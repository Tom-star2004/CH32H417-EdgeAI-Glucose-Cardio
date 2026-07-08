/*
 * bsp_soft_iic.c 本文件为软件模拟IIC协议实现
 * 目标MCU型号 CH32H417(RISC-V,144MHz)
 * 引脚：PB12(SCL) / PB13(SDA)配置为开漏输出，IIC v2.1协议时序
 *
 * 注意事项：
 *   1. 循环等待超时退出，避免死循环
 *   2. SDA在读取ACK/NACK前需配置为开漏输入
 *   3. 通信异常时自动释放总线并报错
 */

#include "bsp_soft_iic.h"
#include "debug.h"   /* Delay_Us() / Delay_Ms() */
#include <stdio.h>

/* =====================================================================
 * 内部 us 延时函数，基于 144MHz 频率保证 IIC 100kbps 波特率/时序
 * ===================================================================== */
static inline void iic_delay(void)
{
    Delay_Us(IIC_HALF_PERIOD_US);   /* 5us 延时 约 100kbps */
}

/* =====================================================================
 * SDA 方向控制实现
 * ===================================================================== */

/**
 * @brief  将SDA(PB13)配置为开漏输出模式
 * @note   用于发送数据和ACK/NACK前的准备
 */
void bsp_soft_iic_sda_dir_out(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;

    GPIO_InitStructure.GPIO_Pin   = IIC_SDA_PIN;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_Out_OD;   /* 开漏输出 */
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_High;
    GPIO_Init(IIC_SDA_PORT, &GPIO_InitStructure);
}

/**
 * @brief  将SDA(PB13)配置为上拉输入模式
 * @note   用于读取ACK/数据前的准备，确保读取时SDA为高电平
 */
void bsp_soft_iic_sda_dir_in(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;

    GPIO_InitStructure.GPIO_Pin   = IIC_SDA_PIN;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_IPU;      /* 上拉输入 */
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_High;
    GPIO_Init(IIC_SDA_PORT, &GPIO_InitStructure);
}

/* =====================================================================
 * 初始化IIC总线
 * ===================================================================== */

/**
 * @brief  初始化PB12(SCL)和PB13(SDA)为开漏输出引脚
 * @return BSP_IIC_OK
 */
uint8_t bsp_soft_iic_init(void)
{
    GPIO_InitTypeDef GPIO_InitStructure;

    /* 使能GPIOB时钟，SCL/SDA引脚位于GPIOB */
    RCC_HB2PeriphClockCmd(IIC_SCL_RCC_CLK | IIC_SDA_RCC_CLK, ENABLE);

    /* 配置SCL(PB12)为开漏输出50MHz */
    GPIO_InitStructure.GPIO_Pin   = IIC_SCL_PIN;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_Out_OD;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_High;
    GPIO_Init(IIC_SCL_PORT, &GPIO_InitStructure);

    /* 配置SDA(PB13)为开漏输出50MHz */
    GPIO_InitStructure.GPIO_Pin   = IIC_SDA_PIN;
    GPIO_InitStructure.GPIO_Mode  = GPIO_Mode_Out_OD;
    GPIO_InitStructure.GPIO_Speed = GPIO_Speed_High;
    GPIO_Init(IIC_SDA_PORT, &GPIO_InitStructure);

    /* 拉高线，SCL/SDA线都为高电平，开漏模式写1拉高，防止浮空电平 */
    BSP_IIC_SCL_HIGH();
    BSP_IIC_SDA_HIGH();
    iic_delay();

    return BSP_IIC_OK;
}

/* =====================================================================
 * 总线恢复
 * ===================================================================== */

/**
 * @brief  IIC总线恢复，发送9个SCL脉冲强制从机释放SDA
 * @note  当SDA被从机异常占用时，通过发送9个时钟脉冲让从机释放SDA
 *        在发送9个脉冲后发送STOP确保总线恢复空闲状态
 * @return BSP_IIC_OK
 */
uint8_t bsp_soft_iic_recover_bus(void)
{
    uint8_t i;

    /* 确认SDA为输出模式，防止被占用 */
    BSP_IIC_SDA_OUT();
    BSP_IIC_SDA_HIGH();
    BSP_IIC_SCL_HIGH();
    iic_delay();

    /* 发送9个SCL时钟脉冲，让从机释放当前字节的SDA */
    for (i = 0; i < 9; i++)
    {
        BSP_IIC_SCL_LOW();
        iic_delay();
        BSP_IIC_SCL_HIGH();
        iic_delay();

        /* 检查SDA是否已释放，空闲状态下应为高电平 */
        if (BSP_IIC_SDA_READ() == Bit_SET)
        {
            break;
        }
    }

    /* 发送STOP恢复总线空闲状态 */
    BSP_IIC_SDA_LOW();
    iic_delay();
    BSP_IIC_SCL_HIGH();
    iic_delay();
    BSP_IIC_SDA_HIGH();
    iic_delay();

    printf("[IIC] Bus recovery done, sent %d SCL pulses\r\n", i + 1);

    return BSP_IIC_OK;
}

/* =====================================================================
 * 起始信号，START
 * ===================================================================== */

/**
 * @brief  产生IIC起始信号
 * @note  时序SCL=1时SDA下降沿
 *        之后SCL=0为发送第一个数据位的基准
 * @return BSP_IIC_OK
 */
uint8_t bsp_soft_iic_start(void)
{
    /* 确认SDA为输出模式 */
    BSP_IIC_SDA_OUT();

    /* START前确保总线空闲，SCL/SDA都为高 */
    BSP_IIC_SDA_HIGH();
    BSP_IIC_SCL_HIGH();
    iic_delay();

    /* SCL为高电平时SDA下降沿产生START信号 */
    BSP_IIC_SDA_LOW();
    iic_delay();

    /* 拉低SCL为发送第一个bit做准备 */
    BSP_IIC_SCL_LOW();
    iic_delay();

    return BSP_IIC_OK;
}

/* =====================================================================
 * 停止信号，STOP
 * ===================================================================== */

/**
 * @brief  产生IIC停止信号，释放总线
 * @note  时序SCL=1时SDA上升沿
 *        之后SCL=1SDA=1恢复总线空闲状态
 * @return BSP_IIC_OK
 */
uint8_t bsp_soft_iic_stop(void)
{
    /* 确认SDA为输出模式 */
    BSP_IIC_SDA_OUT();

    /* 先拉低SDA，等待SCL为高电平时产生上升沿 */
    BSP_IIC_SCL_LOW();
    BSP_IIC_SDA_LOW();
    iic_delay();

    /* 拉高SCL */
    BSP_IIC_SCL_HIGH();
    iic_delay();

    /* SCL为高电平时SDA上升沿产生STOP信号 */
    BSP_IIC_SDA_HIGH();
    iic_delay();

    return BSP_IIC_OK;
}

/* =====================================================================
 * ACK / NACK 应答
 * ===================================================================== */

/**
 * @brief  发送ACK应答信号，SDA为低电平一个时钟周期
 * @note  数据位读取时，通知从机继续发送
 * @return BSP_IIC_OK
 */
uint8_t bsp_soft_iic_send_ack(void)
{
    BSP_IIC_SDA_OUT();

    BSP_IIC_SCL_LOW();
    BSP_IIC_SDA_LOW();    /* SDA = ACK */
    iic_delay();

    BSP_IIC_SCL_HIGH();
    iic_delay();

    BSP_IIC_SCL_LOW();
    iic_delay();

    return BSP_IIC_OK;
}

/**
 * @brief  发送NACK应答信号，SDA为高电平一个时钟周期
 * @note  数据位读取时，通知从机停止发送
 * @return BSP_IIC_OK
 */
uint8_t bsp_soft_iic_send_nack(void)
{
    BSP_IIC_SDA_OUT();

    BSP_IIC_SCL_LOW();
    BSP_IIC_SDA_HIGH();   /* SDA高电平 = NACK */
    iic_delay();

    BSP_IIC_SCL_HIGH();
    iic_delay();

    BSP_IIC_SCL_LOW();
    iic_delay();

    return BSP_IIC_OK;
}

/* =====================================================================
 * 等待ACK应答
 * ===================================================================== */

/**
 * @brief  等待从机ACK应答
 * @note  数据位读取后，释放SDA和SCL，检测SDA是否被从机拉低
 *        超时则返回NACK并释放总线
 * @return BSP_IIC_OK          收到ACK，SDA被从机拉低
 *         BSP_IIC_ERR_NACK    未收到ACK，从机无应答或从机地址错误
 */
uint8_t bsp_soft_iic_wait_ack(void)
{
    uint32_t timeout = IIC_ACK_TIMEOUT;

    /* 配置SDA为上拉输入模式，释放SDA线等待 */
    BSP_IIC_SDA_IN();
    iic_delay();

    /* 拉高SCL，从机在SCL高电平期间输出ACK */
    BSP_IIC_SCL_HIGH();
    iic_delay();

    /* 检测SDA是否被从机拉低，ACK为低电平，超时则返回NACK */
    while (BSP_IIC_SDA_READ() == Bit_SET)
    {
        if (--timeout == 0)
        {
            /* 超时自动释放总线，配置SDA为输出模式 */
            BSP_IIC_SCL_LOW();
            iic_delay();
            BSP_IIC_SDA_OUT();
            bsp_soft_iic_stop();
            return BSP_IIC_ERR_NACK;   /* 未ACK返回NACK错误 */
        }
    }

    /* 收到ACK后拉低SCL完成9个时钟周期 */
    BSP_IIC_SCL_LOW();
    iic_delay();

    /* 配置SDA为开漏输出模式准备下一位 */
    BSP_IIC_SDA_OUT();

    return BSP_IIC_OK;
}

/* =====================================================================
 * 字节发送
 * ===================================================================== */

/**
 * @brief  发送一个字节数据，MSB优先，8个时钟周期
 * @note  之后SCL=0，等待 bsp_soft_iic_wait_ack() 完成第9个时钟周期
 * @param  byte  待发送字节
 * @return BSP_IIC_OK
 */
uint8_t bsp_soft_iic_write_byte(uint8_t byte)
{
    uint8_t i;

    /* 确认SDA为输出模式 */
    BSP_IIC_SDA_OUT();

    for (i = 0; i < 8; i++)
    {
        /* SCL为低电平时准备SDA数据，上升沿有效，下降沿采样（延时） */
        BSP_IIC_SCL_LOW();
        iic_delay();

        /* 确保数据位MSB first */
        if (byte & 0x80)
            BSP_IIC_SDA_HIGH();
        else
            BSP_IIC_SDA_LOW();

        byte <<= 1;        /* 左移准备下一位 */
        iic_delay();       /* SDA建立时间 */

        /* SCL为高电平，从机在SCL高电平期间读取SDA */
        BSP_IIC_SCL_HIGH();
        iic_delay();

        /* SCL为低电平，准备下一位 */
        BSP_IIC_SCL_LOW();
        iic_delay();
    }

    return BSP_IIC_OK;
}

/* =====================================================================
 * 字节读取
 * ===================================================================== */

/**
 * @brief  读取一个字节数据，MSB优先，8个时钟周期
 * @param  p_byte  读取数据存储指针，为NULL时返回错误
 * @param  ack     是否ACK应答，1=发送ACK，0=发送NACK停止
 * @return BSP_IIC_OK  BSP_IIC_ERR_PARAM参数错误
 */
uint8_t bsp_soft_iic_read_byte(uint8_t *p_byte, uint8_t ack)
{
    uint8_t i;
    uint8_t data = 0;

    /* 参数检查 */
    if (p_byte == NULL)
        return BSP_IIC_ERR_PARAM;

    /* 配置SDA为上拉输入模式，准备读取 */
    BSP_IIC_SDA_IN();

    for (i = 0; i < 8; i++)
    {
        /* SCL为低电平，从机准备数据 */
        BSP_IIC_SCL_LOW();
        iic_delay();

        /* 拉高SCL，从机在SCL高电平期间输出数据 */
        BSP_IIC_SCL_HIGH();
        iic_delay();

        /* 确保数据位MSB first */
        data <<= 1;
        if (BSP_IIC_SDA_READ() == Bit_SET)
            data |= 0x01;

        BSP_IIC_SCL_LOW();
        iic_delay();
    }

    *p_byte = data;

    /* 发送ACK或NACK */
    if (ack)
        bsp_soft_iic_send_ack();
    else
        bsp_soft_iic_send_nack();

    return BSP_IIC_OK;
}

/* =====================================================================
 * 寄存器写入
 * ===================================================================== */

/**
 * @brief  向指定寄存器写入一个字节
 * @note  IIC写入时序：
 *        START [dev_addr<<1|W] ACK [reg_addr] ACK [data] ACK STOP
 * @param  dev_addr  7位设备地址，MAX30102为0x57
 * @param  reg_addr  寄存器地址
 * @param  data      写入数据
 * @return BSP_IIC_OK 失败返回错误码
 */
uint8_t bsp_soft_iic_write_reg(uint8_t dev_addr, uint8_t reg_addr, uint8_t data)
{
    uint8_t ret;

    /* 起始信号 */
    ret = bsp_soft_iic_start();
    if (ret != BSP_IIC_OK) return ret;

    /* 发送写设备地址：7位地址左移1位，最低位R/W=0表示写 */
    bsp_soft_iic_write_byte((uint8_t)((dev_addr << 1) & 0xFEU));
    ret = bsp_soft_iic_wait_ack();
    if (ret != BSP_IIC_OK)
    {
        bsp_soft_iic_stop();
        return ret;
    }

    /* 发送目标寄存器地址 */
    bsp_soft_iic_write_byte(reg_addr);
    ret = bsp_soft_iic_wait_ack();
    if (ret != BSP_IIC_OK)
    {
        bsp_soft_iic_stop();
        return ret;
    }

    /* 发送数据 */
    bsp_soft_iic_write_byte(data);
    ret = bsp_soft_iic_wait_ack();
    if (ret != BSP_IIC_OK)
    {
        bsp_soft_iic_stop();
        return ret;
    }

    /* 停止信号 */
    bsp_soft_iic_stop();

    return BSP_IIC_OK;
}

/* =====================================================================
 * 寄存器读取
 * ===================================================================== */

/**
 * @brief  从指定寄存器读取一个字节
 * @note  IIC读取时序：
 *        START [dev_addr<<1|W] ACK [reg_addr] ACK
 *        ReSTART [dev_addr<<1|R] ACK [data] NACK STOP
 * @param  dev_addr  7位设备地址
 * @param  reg_addr  寄存器地址
 * @param  p_data    读取数据存储指针，为NULL时返回错误
 * @return BSP_IIC_OK 失败返回错误码
 */
uint8_t bsp_soft_iic_read_reg(uint8_t dev_addr, uint8_t reg_addr, uint8_t *p_data)
{
    uint8_t ret;

    /* 参数检查 */
    if (p_data == NULL)
        return BSP_IIC_ERR_PARAM;

    /* 起始 + 写设备地址 */
    ret = bsp_soft_iic_start();
    if (ret != BSP_IIC_OK) return ret;

    bsp_soft_iic_write_byte((uint8_t)((dev_addr << 1) & 0xFEU));
    ret = bsp_soft_iic_wait_ack();
    if (ret != BSP_IIC_OK) { bsp_soft_iic_stop(); return ret; }

    /* 发送目标寄存器地址 */
    bsp_soft_iic_write_byte(reg_addr);
    ret = bsp_soft_iic_wait_ack();
    if (ret != BSP_IIC_OK) { bsp_soft_iic_stop(); return ret; }

    /* 重新起始ReSTART，配置为读模式 */
    ret = bsp_soft_iic_start();
    if (ret != BSP_IIC_OK) return ret;

    /* 发送读设备地址：7位地址左移1位，最低位R/W=1表示读 */
    bsp_soft_iic_write_byte((uint8_t)((dev_addr << 1) | 0x01U));
    ret = bsp_soft_iic_wait_ack();
    if (ret != BSP_IIC_OK) { bsp_soft_iic_stop(); return ret; }

    /* 读取数据，字节后NACK */
    bsp_soft_iic_read_byte(p_data, 0);

    /* 停止信号 */
    bsp_soft_iic_stop();

    return BSP_IIC_OK;
}

/* =====================================================================
 * 多字节写入
 * ===================================================================== */

/**
 * @brief  向连续寄存器写入多个字节，寄存器地址自增
 * @param  dev_addr  7位设备地址
 * @param  reg_addr  起始寄存器地址
 * @param  p_data    数据缓冲区指针，为NULL时返回错误
 * @param  len       写入字节数量 > 0
 * @return BSP_IIC_OK 失败返回错误码
 */
uint8_t bsp_soft_iic_write_regs(uint8_t dev_addr, uint8_t reg_addr,
                                 uint8_t *p_data, uint8_t len)
{
    uint8_t ret;
    uint8_t i;

    /* 参数检查 */
    if (p_data == NULL || len == 0)
        return BSP_IIC_ERR_PARAM;

    /* 起始 + 写设备地址 */
    ret = bsp_soft_iic_start();
    if (ret != BSP_IIC_OK) return ret;

    bsp_soft_iic_write_byte((uint8_t)((dev_addr << 1) & 0xFEU));
    ret = bsp_soft_iic_wait_ack();
    if (ret != BSP_IIC_OK) { bsp_soft_iic_stop(); return ret; }

    /* 起始寄存器地址 */
    bsp_soft_iic_write_byte(reg_addr);
    ret = bsp_soft_iic_wait_ack();
    if (ret != BSP_IIC_OK) { bsp_soft_iic_stop(); return ret; }

    /* 连续写入 len 个字节 */
    for (i = 0; i < len; i++)
    {
        bsp_soft_iic_write_byte(p_data[i]);
        ret = bsp_soft_iic_wait_ack();
        if (ret != BSP_IIC_OK) { bsp_soft_iic_stop(); return ret; }
    }

    /* 停止信号 */
    bsp_soft_iic_stop();

    return BSP_IIC_OK;
}

/* =====================================================================
 * 多字节读取
 * ===================================================================== */

/**
 * @brief  从连续寄存器读取多个字节，寄存器地址自增
 * @param  dev_addr  7位设备地址
 * @param  reg_addr  起始寄存器地址
 * @param  p_data    读取数据缓冲区指针，为NULL时返回错误，缓冲区>=len
 * @param  len       读取字节数量 > 0
 * @return BSP_IIC_OK 失败返回错误码
 */
uint8_t bsp_soft_iic_read_regs(uint8_t dev_addr, uint8_t reg_addr,
                                uint8_t *p_data, uint8_t len)
{
    uint8_t ret;
    uint8_t i;

    /* 参数检查 */
    if (p_data == NULL || len == 0)
        return BSP_IIC_ERR_PARAM;

    /* 起始 + 写设备地址 */
    ret = bsp_soft_iic_start();
    if (ret != BSP_IIC_OK) return ret;

    bsp_soft_iic_write_byte((uint8_t)((dev_addr << 1) & 0xFEU));
    ret = bsp_soft_iic_wait_ack();
    if (ret != BSP_IIC_OK) { bsp_soft_iic_stop(); return ret; }

    /* 起始寄存器地址 */
    bsp_soft_iic_write_byte(reg_addr);
    ret = bsp_soft_iic_wait_ack();
    if (ret != BSP_IIC_OK) { bsp_soft_iic_stop(); return ret; }

    /* 重新起始配置为读模式 */
    ret = bsp_soft_iic_start();
    if (ret != BSP_IIC_OK) return ret;

    bsp_soft_iic_write_byte((uint8_t)((dev_addr << 1) | 0x01U));
    ret = bsp_soft_iic_wait_ack();
    if (ret != BSP_IIC_OK) { bsp_soft_iic_stop(); return ret; }

    /* 连续读取，前(len-1)个字节ACK，最后一个字节NACK */
    for (i = 0; i < len; i++)
    {
        uint8_t send_ack = (i < (len - 1)) ? 1U : 0U;
        bsp_soft_iic_read_byte(&p_data[i], send_ack);
    }

    /* 停止信号 */
    bsp_soft_iic_stop();

    return BSP_IIC_OK;
}

/* =====================================================================
 * IIC设备扫描函数
 * ===================================================================== */

/**
 * @brief  扫描IIC总线0x01~0x7E，打印有ACK应答的设备地址
 * @note  通过串口打印ACK应答的7位或8位地址，确认IIC通信是否正常
 * @return BSP_IIC_OK
 */
uint8_t bsp_soft_iic_scan_device(void)
{
    uint8_t  addr;
    uint8_t  found = 0;
    uint8_t  ret;

    printf("[IIC SCAN] Scanning bus 0x01~0x7E ...\r\n");

    for (addr = 0x01; addr <= 0x7E; addr++)
    {
        /* 发送起始信号 */
        ret = bsp_soft_iic_start();
        if (ret != BSP_IIC_OK) continue;

        /* 发送设备地址（写模式） */
        bsp_soft_iic_write_byte((uint8_t)((addr << 1) & 0xFEU));
        ret = bsp_soft_iic_wait_ack();

        if (ret == BSP_IIC_OK)
        {
            printf("[IIC SCAN] Found device at 0x%02X (7-bit)\r\n", addr);
            found++;
        }

        bsp_soft_iic_stop();
    }

    if (found == 0)
    {
        printf("[IIC SCAN] No devices found on bus\r\n");
    }
    else
    {
        printf("[IIC SCAN] Total %d device(s) found\r\n", found);
    }

    return BSP_IIC_OK;
}
