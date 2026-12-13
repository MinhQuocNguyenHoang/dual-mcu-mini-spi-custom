#include "stm32f1xx.h"
#include "bsp_laundry_io.h"

#define PIN(n) (1UL << (n))

typedef struct {
    GPIO_TypeDef *port;
    uint8_t       pin;
} gpio_pin_t;

static const gpio_pin_t rgb_pins[HAL_LAUNDRY_MACHINE_COUNT][3] = {
    { {GPIOA, 0},  {GPIOA, 1},  {GPIOA, 2}  }, /* Washer 1: PA0(R), PA1(G), PA2(B) */
    { {GPIOB, 12}, {GPIOB, 13}, {GPIOB, 14} }, /* Washer 2: PB12(R), PB13(G), PB14(B) */
    { {GPIOB, 1},  {GPIOB, 10}, {GPIOB, 11} }  /* Washer 3: PB1(R), PB10(G), PB11(B) */
};

static const gpio_pin_t btn_pins[HAL_LAUNDRY_MACHINE_COUNT] = {
    {GPIOA, 3},  /* Washer 1 BTN: PA3 */
    {GPIOB, 15}, /* Washer 2 BTN: PB15 */
    {GPIOB, 8}   /* Washer 3 BTN: PB8 */
};

static void gpio_config_out_pp_2mhz(GPIO_TypeDef *port, uint8_t pin)
{
    volatile uint32_t *cr  = (pin < 8) ? &port->CRL : &port->CRH;
    uint8_t            pos = (uint8_t)((pin & 0x07) * 4);

    *cr &= ~(0xFUL << pos);
    *cr |=  (0x2UL << pos);
}

static void gpio_config_in_pullup(GPIO_TypeDef *port, uint8_t pin)
{
    volatile uint32_t *cr  = (pin < 8) ? &port->CRL : &port->CRH;
    uint8_t            pos = (uint8_t)((pin & 0x07) * 4);

    *cr &= ~(0xFUL << pos);
    *cr |=  (0x8UL << pos);
    port->BSRR = PIN(pin);
}

static void gpio_write_pin(GPIO_TypeDef *port, uint8_t pin, uint8_t high)
{
    if (high != 0)
    {
        port->BSRR = PIN(pin);
    }
    else
    {
        port->BRR = PIN(pin);
    }
}

void bsp_laundry_io_init(void)
{
    uint8_t m;
    uint8_t c;

    RCC->APB2ENR |= RCC_APB2ENR_IOPAEN | RCC_APB2ENR_IOPBEN;

    for (m = 0; m < HAL_LAUNDRY_MACHINE_COUNT; m++)
    {
        for (c = 0; c < 3; c++)
        {
            gpio_config_out_pp_2mhz(rgb_pins[m][c].port, rgb_pins[m][c].pin);
        }
        hal_laundry_set_rgb(m, 0, 0, 0);

        gpio_config_in_pullup(btn_pins[m].port, btn_pins[m].pin);
    }

    /* PB2: Heartbeat LED trên board WeAct Studio (Active-High -> mặc định tắt = LOW) */
    gpio_config_out_pp_2mhz(GPIOB, 2);
    hal_laundry_set_heartbeat(0);
}

void hal_laundry_set_rgb(uint8_t machine_idx, uint8_t r, uint8_t g, uint8_t b)
{
    uint8_t levels[3];
    uint8_t c;

    if (machine_idx >= HAL_LAUNDRY_MACHINE_COUNT)
    {
        return;
    }

    levels[0] = (r != 0) ? 1 : 0;
    levels[1] = (g != 0) ? 1 : 0;
    levels[2] = (b != 0) ? 1 : 0;

    for (c = 0; c < 3; c++)
    {
        uint8_t pin_high = (BSP_RGB_ACTIVE_LOW != 0) ? (uint8_t)(levels[c] == 0) : levels[c];
        gpio_write_pin(rgb_pins[machine_idx][c].port, rgb_pins[machine_idx][c].pin, pin_high);
    }
}

uint8_t hal_laundry_read_button(uint8_t machine_idx)
{
    if (machine_idx >= HAL_LAUNDRY_MACHINE_COUNT)
    {
        return 0;
    }

    return ((btn_pins[machine_idx].port->IDR & PIN(btn_pins[machine_idx].pin)) == 0) ? 1 : 0;
}

void hal_laundry_set_heartbeat(uint8_t on)
{
    gpio_write_pin(GPIOB, 2, (on != 0) ? 1 : 0);
}