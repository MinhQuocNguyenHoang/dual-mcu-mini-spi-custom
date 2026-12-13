#include "stm32f1xx.h"
#include "bsp_i2c_bus.h"
#define I2C_SCL_PIN (6)
#define I2C_SDA_PIN (7)
static void i2c_delay(void)
{
    volatile uint32_t cnt = 25;
    while (cnt > 0)
    {
        cnt--;
    }
}
static void scl_high(void)
{
    GPIOB->BSRR = (1UL << I2C_SCL_PIN);
}
static void scl_low(void)
{
    GPIOB->BRR = (1UL << I2C_SCL_PIN);
}
static void sda_high(void)
{
    GPIOB->BSRR = (1UL << I2C_SDA_PIN);
}
static void sda_low(void)
{
    GPIOB->BRR = (1UL << I2C_SDA_PIN);
}
static uint8_t sda_read(void)
{
    return ((GPIOB->IDR & (1UL << I2C_SDA_PIN)) != 0) ? 1 : 0;
}
static void i2c_start(void)
{
    sda_high();
    scl_high();
    i2c_delay();
    sda_low();
    i2c_delay();
    scl_low();
    i2c_delay();
}
static void i2c_stop(void)
{
    sda_low();
    i2c_delay();
    scl_high();
    i2c_delay();
    sda_high();
    i2c_delay();
}
static uint8_t i2c_write_byte(uint8_t byte)
{
    uint8_t bit;
    uint8_t ack;
    for (bit = 0; bit < 8; bit++)
    {
        if ((byte & 0x80) != 0)
        {
            sda_high();
        }
        else
        {
            sda_low();
        }
        i2c_delay();
        scl_high();
        i2c_delay();
        scl_low();
        byte = (uint8_t)(byte << 1);
    }
    sda_high();
    i2c_delay();
    scl_high();
    i2c_delay();
    ack = (sda_read() == 0) ? 1 : 0;
    scl_low();
    i2c_delay();
    return ack;
}
static uint8_t i2c_read_byte(uint8_t send_ack)
{
    uint8_t bit;
    uint8_t val = 0;
    sda_high();
    for (bit = 0; bit < 8; bit++)
    {
        val = (uint8_t)(val << 1);
        scl_high();
        i2c_delay();
        if (sda_read() != 0)
        {
            val |= 0x01;
        }
        scl_low();
        i2c_delay();
    }
    if (send_ack != 0)
    {
        sda_low();
    }
    else
    {
        sda_high();
    }
    i2c_delay();
    scl_high();
    i2c_delay();
    scl_low();
    sda_high();
    i2c_delay();
    return val;
}
void bsp_i2c_init(void)
{
    uint8_t i;
    RCC->APB2ENR |= RCC_APB2ENR_IOPBEN;
    /* PB6 (SCL) & PB7 (SDA): General Purpose Output Open-Drain 2 MHz (CNF=01, MODE=10 -> 0x6) */
    GPIOB->CRL &= ~((0xFUL << (I2C_SCL_PIN * 4)) | (0xFUL << (I2C_SDA_PIN * 4)));
    GPIOB->CRL |=  ((0x6UL << (I2C_SCL_PIN * 4)) | (0x6UL << (I2C_SDA_PIN * 4)));
    scl_high();
    sda_high();
    for (i = 0; i < 9; i++)
    {
        scl_low();
        i2c_delay();
        scl_high();
        i2c_delay();
    }
    i2c_stop();
}
uint8_t bsp_i2c_write(uint8_t addr7, const uint8_t *data, size_t len)
{
    size_t i;
    if ((data == NULL) && (len > 0))
    {
        return 0;
    }
    i2c_start();
    if (i2c_write_byte((uint8_t)(addr7 << 1)) == 0)
    {
        i2c_stop();
        return 0;
    }
    for (i = 0; i < len; i++)
    {
        if (i2c_write_byte(data[i]) == 0)
        {
            i2c_stop();
            return 0;
        }
    }
    i2c_stop();
    return 1;
}
uint8_t bsp_i2c_read(uint8_t addr7, uint8_t *out_data, size_t len)
{
    size_t i;
    if ((out_data == NULL) || (len == 0))
    {
        return 0;
    }
    i2c_start();
    if (i2c_write_byte((uint8_t)((addr7 << 1) | 0x01)) == 0)
    {
        i2c_stop();
        return 0;
    }
    for (i = 0; i < len; i++)
    {
        uint8_t send_ack = ((i + 1) < len) ? 1 : 0;
        out_data[i] = i2c_read_byte(send_ack);
    }
    i2c_stop();
    return 1;
}