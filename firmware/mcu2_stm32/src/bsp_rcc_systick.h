#ifndef BSP_RCC_SYSTICK_H
#define BSP_RCC_SYSTICK_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define BSP_SYSCLK_HZ 72000000 /*72 MHz*/
#define BSP_PCLK1_HZ (BSP_SYSCLK_HZ / 2) /*APB1 Clock*/
#define BSP_PCLK2_HZ BSP_SYSCLK_HZ /*APB2 Clock*/
void bsp_clock_init(void);
void bsp_systick_init(void);
void bsp_delay_ms(uint32_t ms);
#ifdef __cplusplus
}
#endif
#endif /* BSP_RCC_SYSTICK_H */