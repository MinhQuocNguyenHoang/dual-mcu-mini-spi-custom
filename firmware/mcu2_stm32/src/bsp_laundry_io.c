#include "stm32f1xx.h"
#include "bsp_laundry_io.h"

#define PIN(n) (1UL << (n))

typedef struct
{
    GPIO_TypeDef *port;
    uint8_t pin;
} gpio_pin_t;

static const gpio_pin_t rgb_pins[HAL_LAUNDRY_MACHINE_COUNT][3] = {
    {{GPIOB, 12}, {GPIOB, 13}, {GPIOB, 14}}, /* Washer 1: PB12(R), PB13(G), PB14(B) */
    {{GPIOB, 5}, {GPIOB, 8}, {GPIOB, 9}}     /* Washer 2: PB5(R), PB8(G), PB9(B) */
};

static const gpio_pin_t btn_pins[HAL_LAUNDRY_MACHINE_COUNT] = {
    {GPIOA, 8},  /* Washer 1 BTN: PA8 */
    {GPIOB, 15}  /* Washer 2 BTN: PB15 */
};

/* Trang thai mau mong muon & bien quet slot co dinh 0.5 ms/may (chung tro 3.3V) */
static volatile uint8_t rgb_target[HAL_LAUNDRY_MACHINE_COUNT][3];
static volatile uint8_t rgb_io_ready = 0;
static uint8_t rgb_mux_machine = 0;
static uint8_t rgb_color_slot[HAL_LAUNDRY_MACHINE_COUNT];

static void gpio_config_out_pp_2mhz(GPIO_TypeDef *port, uint8_t pin)
{
    volatile uint32_t *cr = (pin < 8) ? &port->CRL : &port->CRH;
    uint8_t pos = (uint8_t)((pin & 0x07) * 4);

    *cr &= ~(0xFUL << pos);
    *cr |= (0x2UL << pos);
}

static void gpio_config_in_pullup(GPIO_TypeDef *port, uint8_t pin)
{
    volatile uint32_t *cr = (pin < 8) ? &port->CRL : &port->CRH;
    uint8_t pos = (uint8_t)((pin & 0x07) * 4);

    *cr &= ~(0xFUL << pos);
    *cr |= (0x8UL << pos);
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
            gpio_write_pin(rgb_pins[m][c].port, rgb_pins[m][c].pin, (BSP_RGB_ACTIVE_LOW != 0) ? 1 : 0);
            rgb_target[m][c] = 0;
        }

        gpio_config_in_pullup(btn_pins[m].port, btn_pins[m].pin);
    }

    /* PB2: Heartbeat LED trên board WeAct Studio (Active-High -> mặc định tắt = LOW) */
    gpio_config_out_pp_2mhz(GPIOB, 2);
    hal_laundry_set_heartbeat(0);
    rgb_io_ready = 1;
}

void bsp_laundry_rgb_mux_tick(void)
{
    uint8_t off_level = (BSP_RGB_ACTIVE_LOW != 0) ? 1U : 0U;
    uint8_t on_level = (BSP_RGB_ACTIVE_LOW != 0) ? 0U : 1U;
    uint8_t m;
    uint8_t c;
    uint8_t step;

    if (rgb_io_ready == 0)
    {
        return;
    }

    /* Tat toan bo kenh truoc khi bat duy nhat 1 kenh -> khong bi sut ap chung tro */
    for (m = 0; m < HAL_LAUNDRY_MACHINE_COUNT; m++)
    {
        for (c = 0; c < 3; c++)
        {
            gpio_write_pin(rgb_pins[m][c].port, rgb_pins[m][c].pin, off_level);
        }
    }

    /* Moi may co 1 time-slot co dinh 50% (doc lap hoan toan, may kia tat cung khong nhuong slot) */
    m = rgb_mux_machine;
    rgb_mux_machine = (uint8_t)((rgb_mux_machine + 1U) % HAL_LAUNDRY_MACHINE_COUNT);

    for (step = 0; step < 3U; step++)
    {
        c = (uint8_t)((rgb_color_slot[m] + step) % 3U);
        if (rgb_target[m][c] != 0)
        {
            gpio_write_pin(rgb_pins[m][c].port, rgb_pins[m][c].pin, on_level);
            rgb_color_slot[m] = (uint8_t)((c + 1U) % 3U);
            return;
        }
    }
}

void hal_laundry_set_rgb(uint8_t machine_idx, uint8_t r, uint8_t g, uint8_t b)
{
    if (machine_idx >= HAL_LAUNDRY_MACHINE_COUNT)
    {
        return;
    }

    rgb_target[machine_idx][0] = (r != 0) ? 1U : 0U;
    rgb_target[machine_idx][1] = (g != 0) ? 1U : 0U;
    rgb_target[machine_idx][2] = (b != 0) ? 1U : 0U;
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