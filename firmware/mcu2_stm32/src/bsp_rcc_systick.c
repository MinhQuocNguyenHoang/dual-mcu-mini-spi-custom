#include "bsp_rcc_systick.h"
#include "hal_time.h"
#include "stm32f1xx.h"
static volatile uint32_t tick_ms;
void SysTick_Handler(void)
{
    tick_ms++;
}
uint32_t hal_time_get_ms(void)
{
    return tick_ms;
}
void bsp_systick_init(void)
{
    if (SysTick_Config(BSP_SYSCLK_HZ / 1000) != 0) /*số tick = BSP_SYSCLK_HZ / 1000 (1 ms)*/
    {
        while (1)
        {
        }
    }
}
void bsp_delay_ms(uint32_t ms)
{
    uint32_t start = hal_time_get_ms(); /*thời điểm bắt đầu*/
    while(hal_time_get_ms() - start < ms)
    {
        /*Chờ, không làm gì*/
    }
}
void bsp_clock_init(void)
{
    /*Bật HSE*/
    RCC->CR |= RCC_CR_HSEON;
    /*Kiểm tra HSE ổn định hay chưa*/
    while((RCC->CR & RCC_CR_HSERDY) == 0)
    {
        /*Chờ HSE ổn định*/
    }
    /*Cấu hình Flash Latency*/
    FLASH->ACR |= FLASH_ACR_PRFTBE; /*bật Prefetch buffer*/
    FLASH->ACR &= ~FLASH_ACR_LATENCY; /*xóa các bit LATENCY cũ*/
    FLASH->ACR |=  FLASH_ACR_LATENCY_2; /*cấu hình 2 wait states vì SYSCLK là 72 MHz*/
    /*Cấu hình PLL*/
    RCC->CFGR |= RCC_CFGR_PLLSRC; /*chọn HSE làm nguồn PLL*/
    RCC->CFGR &= ~RCC_CFGR_PLLXTPRE; /*HSE không chia 2 trước khi đưa vào PLL*/
    RCC->CFGR &= ~RCC_CFGR_PLLMULL; /*xóa các bit PLLMUL cũ*/
    RCC->CFGR |= RCC_CFGR_PLLMULL9; /*cấu hình PLL nhân 9 để 8 MHz * 9 = 72 MHz*/
    /*Bật PLL*/
    RCC->CR |= RCC_CR_PLLON;;
    /*Kiểm tra PLL ổn định hay chưa*/
    while((RCC->CR & RCC_CR_PLLRDY) == 0)
    {
        /*Chờ PLL ổn định*/
    }
    /*Chuyển SYSCLK sang PLL*/
    RCC->CFGR &= ~RCC_CFGR_SW; /*xóa các bit SW cũ*/
    RCC->CFGR |=  RCC_CFGR_SW_PLL; 
    /*Kiểm tra clockđã chuyển thành công hay chưa*/
    while((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_PLL)
    {
        /*Chờ chuyển thành công*/
    }
    /* Cấu hình APB1 Prescaler */
    RCC->CFGR &= ~RCC_CFGR_PPRE1;
    RCC->CFGR |= RCC_CFGR_PPRE1_DIV2;
}