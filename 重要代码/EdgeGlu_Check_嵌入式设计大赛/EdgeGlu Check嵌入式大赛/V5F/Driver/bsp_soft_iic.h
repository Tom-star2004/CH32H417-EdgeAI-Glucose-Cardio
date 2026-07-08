/*
 * bsp_soft_iic.h 本文件为软件模拟IIC协议头文件
 * 目标MCU型号 CH32H417(RISC-V)
 * 默认引脚：PB12(SCL) / PB13(SDA)配置为开漏输出
 *
 * 用户可修改"硬件接口"的宏定义，具体查看 .c 文件中的实现
 */

#ifndef __BSP_SOFT_IIC_H
#define __BSP_SOFT_IIC_H

#include "ch32h417.h"
#include <stdint.h>

/* =====================================================================
 * 硬件接口参数，用户可直接修改以下参数，
 * SCL 默认：PB12
 * SDA 默认：PB13
 * 注意：PB8/PB9 已被板载I2C占用，PB10/PB11为 UART3引脚
 * ===================================================================== */

/* SCL 引脚：PB12 */
#define IIC_SCL_RCC_CLK     RCC_HB2Periph_GPIOB
#define IIC_SCL_PORT        GPIOB
#define IIC_SCL_PIN         GPIO_Pin_12

/* SDA 引脚：PB13 */
#define IIC_SDA_RCC_CLK     RCC_HB2Periph_GPIOB
#define IIC_SDA_PORT        GPIOB
#define IIC_SDA_PIN         GPIO_Pin_13

/* =====================================================================
 * 时钟参数配置，基于当前 CH32H417 工程的软件 IIC 时序设置
 * IIC_HALF_PERIOD_US：半周期时间us，5us 约 100kbps
 * IIC_ACK_TIMEOUT    ：等待ACK循环超时值，防止死循环异常
 * IIC_BUS_TIMEOUT    ：总线超时循环次数，约100ms@144MHz
 * ===================================================================== */
#define IIC_HALF_PERIOD_US      5U        /* IIC 半周期：5us 约 100kbps */
#define IIC_ACK_TIMEOUT         1000U     /* ACK 等待超时值：约几千us */
#define IIC_BUS_TIMEOUT         1440000U  /* 总线超时值：约100ms@144MHz */

/* =====================================================================
 * GPIO操作宏（可扩展宏查看）
 * ===================================================================== */
#define BSP_IIC_SCL_HIGH()    GPIO_SetBits(IIC_SCL_PORT,   IIC_SCL_PIN)
#define BSP_IIC_SCL_LOW()     GPIO_ResetBits(IIC_SCL_PORT, IIC_SCL_PIN)
#define BSP_IIC_SDA_HIGH()    GPIO_SetBits(IIC_SDA_PORT,   IIC_SDA_PIN)
#define BSP_IIC_SDA_LOW()     GPIO_ResetBits(IIC_SDA_PORT, IIC_SDA_PIN)
#define BSP_IIC_SDA_READ()    GPIO_ReadInputDataBit(IIC_SDA_PORT, IIC_SDA_PIN)

/* SDA方向控制宏（内部调用） */
#define BSP_IIC_SDA_OUT()     bsp_soft_iic_sda_dir_out()
#define BSP_IIC_SDA_IN()      bsp_soft_iic_sda_dir_in()

/* =====================================================================
 * 错误码定义，统一使用 uint8_t：0=成功，非0=失败
 * ===================================================================== */
typedef enum
{
    BSP_IIC_OK          = 0x00U,  /* 成功 */
    BSP_IIC_ERR_TIMEOUT = 0x01U,  /* 等待超时异常 */
    BSP_IIC_ERR_NACK    = 0x02U,  /* 从机未ACK应答 */
    BSP_IIC_ERR_PARAM   = 0x03U,  /* 参数错误指针无效 */
    BSP_IIC_ERR_BUS     = 0x04U,  /* 总线忙异常 */
} BSP_IIC_ErrCode_t;

/* =====================================================================
 * 函数声明
 * ===================================================================== */

/**
 * @brief  将SDA配置为开漏输出模式
 * @note   内部使用，可调用 BSP_IIC_SDA_OUT() 宏
 */
void bsp_soft_iic_sda_dir_out(void);

/**
 * @brief  将SDA配置为上拉输入模式，读取从机/ACK时使用
 * @note   内部使用，可调用 BSP_IIC_SDA_IN() 宏
 */
void bsp_soft_iic_sda_dir_in(void);

/**
 * @brief  初始化IIC总线
 * @note  使用GPIOB时钟，配置PB12/PB13为开漏输出引脚，SCL/SDA上拉
 * @return BSP_IIC_OK
 */
uint8_t bsp_soft_iic_init(void);

/**
 * @brief IIC总线恢复
 * @note 异常时发送9个SCL时钟脉冲，强制从机释放SDA总线
 * @return BSP_IIC_OK
 */
uint8_t bsp_soft_iic_recover_bus(void);

/**
 * @brief  产生IIC起始信号START
 * @note  SCL为高电平时SDA下降沿，符合IIC v2.1协议要求
 * @return BSP_IIC_OK
 */
uint8_t bsp_soft_iic_start(void);

/**
 * @brief  产生IIC停止信号STOP，释放总线
 * @note  SCL为高电平时SDA上升沿，恢复总线空闲状态
 * @return BSP_IIC_OK
 */
uint8_t bsp_soft_iic_stop(void);

/**
 * @brief  产生ACK应答信号
 * @note  数据位读取时发送一个位周期的ACK通知从机继续
 * @return BSP_IIC_OK
 */
uint8_t bsp_soft_iic_send_ack(void);

/**
 * @brief  产生NACK应答信号
 * @note  数据位读取时发送一个位周期的NACK通知从机停止
 * @return BSP_IIC_OK
 */
uint8_t bsp_soft_iic_send_nack(void);

/**
 * @brief  等待从机ACK应答
 * @note  SDA配置为上拉，SCL为高电平时检测SDA是否被从机拉低
 *        超时则返回NACK并释放总线
 * @return BSP_IIC_OK收到ACK
 *         BSP_IIC_ERR_NACK未收到ACK从机无应答
 */
uint8_t bsp_soft_iic_wait_ack(void);

/**
 * @brief  发送一个字节数据，MSB优先
 * @param  byte  待发送字节
 * @return BSP_IIC_OK
 */
uint8_t bsp_soft_iic_write_byte(uint8_t byte);

/**
 * @brief  读取一个字节数据，MSB优先
 * @param  p_byte  读取数据存储指针，为NULL时返回错误
 * @param  ack     是否ACK应答，1=发送ACK，0=发送NACK
 * @return BSP_IIC_OK  BSP_IIC_ERR_PARAM参数错误
 */
uint8_t bsp_soft_iic_read_byte(uint8_t *p_byte, uint8_t ack);

/**
 * @brief  向指定寄存器写入一个字节
 * @note  协议格式：START写地址ACK寄存器地址ACK数据ACKSTOP
 * @param  dev_addr  7位设备地址，MAX30102为0x57
 * @param  reg_addr  目标寄存器地址
 * @param  data      写入数据
 * @return BSP_IIC_OK 失败返回错误码
 */
uint8_t bsp_soft_iic_write_reg(uint8_t dev_addr, uint8_t reg_addr, uint8_t data);

/**
 * @brief  从指定寄存器读取一个字节
 * @note  协议格式：START写地址ACK寄存器地址ACKReSTART读地址ACK数据NACKSTOP
 * @param  dev_addr  7位设备地址
 * @param  reg_addr  目标寄存器地址
 * @param  p_data    读取数据存储指针，为NULL时返回错误
 * @return BSP_IIC_OK 失败返回错误码
 */
uint8_t bsp_soft_iic_read_reg(uint8_t dev_addr, uint8_t reg_addr, uint8_t *p_data);

/**
 * @brief  向连续寄存器写入多个字节
 * @param  dev_addr  7位设备地址
 * @param  reg_addr  起始寄存器地址
 * @param  p_data    数据缓冲区指针，为NULL时返回错误
 * @param  len       写入字节数量 > 0
 * @return BSP_IIC_OK 失败返回错误码
 */
uint8_t bsp_soft_iic_write_regs(uint8_t dev_addr, uint8_t reg_addr,
                                 uint8_t *p_data, uint8_t len);

/**
 * @brief  从连续寄存器读取多个字节
 * @param  dev_addr  7位设备地址
 * @param  reg_addr  起始寄存器地址
 * @param  p_data    读取数据缓冲区指针，为NULL时返回错误，缓冲区>=len
 * @param  len       读取字节数量 > 0
 * @return BSP_IIC_OK 失败返回错误码
 */
uint8_t bsp_soft_iic_read_regs(uint8_t dev_addr, uint8_t reg_addr,
                                uint8_t *p_data, uint8_t len);

/**
 * @brief  扫描IIC总线设备地址，打印有ACK应答的地址
 * @note  扫描0x01~0x7E，通过串口打印ACK应答的7位或8位地址
 * @return BSP_IIC_OK
 */
uint8_t bsp_soft_iic_scan_device(void);

#endif /* __BSP_SOFT_IIC_H */
