#include <stdint.h>
/*Khai báo các mốc địa chỉ lấy từ linker script
  Sử dụng từ khóa "extern" để SRAM không cấp phát thêm vùng nhớ cho các địa chỉ này*/
extern uint32_t _estack; /*địa chỉ kết thúc của stack (SRAM)*/
extern uint32_t _sidata; /*địa chỉ nguồn lưu giá trị gốc trên Flash*/
extern uint32_t _sdata; /*địa chỉ bắt đầu cho vùng .data trên SRAM*/
extern uint32_t _edata; /*địa chỉ kết thúc cho vùng.data trên SRAM*/
extern uint32_t _sbss; /*địa chỉ bắt đầu cho vùng .bss trên SRAM*/
extern uint32_t _ebss; /*địa chỉ kết thúc cho vùng .bss trên SRAM*/
/*Khai báo entry point của chương trình và các hàm xử lý*/
void Reset_Handler(void);
void Default_Handler(void);
extern int main(void); /*sử dụng "extern" để biết main() được định nghĩa trong file khác*/
/*Khai báo các hàm xử lý Exception và Interrupt*/
void NMI_Handler(void) __attribute__((weak, alias("Default_Handler")));
void HardFault_Handler(void) __attribute__((weak, alias("Default_Handler")));
void MemManage_Handler(void) __attribute__((weak, alias("Default_Handler")));
void BusFault_Handler(void) __attribute__((weak, alias("Default_Handler")));
void UsageFault_Handler(void) __attribute__((weak, alias("Default_Handler")));
void SVC_Handler(void) __attribute__((weak, alias("Default_Handler")));
void DebugMon_Handler(void) __attribute__((weak, alias("Default_Handler")));
void PendSV_Handler(void) __attribute__((weak, alias("Default_Handler")));
void SysTick_Handler(void) __attribute__((weak, alias("Default_Handler")));
void WWDG_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void PVD_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TAMPER_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void RTC_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void FLASH_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void RCC_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void EXTI0_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void EXTI1_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void EXTI2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void EXTI3_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void EXTI4_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel1_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel3_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel4_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel5_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel6_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void DMA1_Channel7_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void ADC1_2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USB_HP_CAN1_TX_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USB_LP_CAN1_RX0_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void CAN1_RX1_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void CAN1_SCE_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void EXTI9_5_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM1_BRK_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM1_UP_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM1_TRG_COM_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM1_CC_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM3_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void TIM4_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void I2C1_EV_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void I2C1_ER_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void I2C2_EV_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void I2C2_ER_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void SPI1_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void SPI2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USART1_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USART2_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USART3_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void EXTI15_10_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void RTC_Alarm_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
void USBWakeUp_IRQHandler(void) __attribute__((weak, alias("Default_Handler")));
const uint32_t* vector_table[] __attribute__((section(".isr_vector"))) = {
    &_estack, /*0x0000: khởi tạo giá trị Stack Pointer (SP)*/
    (uint32_t*)&Reset_Handler, /*0x0004: Reset Handler*/
    (uint32_t*)&NMI_Handler, /*0x0008: NMI Handler*/
    (uint32_t*)&HardFault_Handler, /*0x000C: Hard fault Handler*/
    (uint32_t*)&MemManage_Handler, /*0x0010: Memory management fault Handler*/
    (uint32_t*)&BusFault_Handler, /*0x0014: Bus fault Handler*/
    (uint32_t*)&UsageFault_Handler, /*0x0018: Usage fault Handler*/
    0,                             /*0x001C: Reserved*/
    0,                             /*0x0020: Reserved*/
    0,                             /*0x0024: Reserved*/
    0,                             /*0x0028: Reserved*/   
    (uint32_t*)&SVC_Handler, /*0x002C: SVCall Handler*/
    0,                             /*0x0030: Reserved*/
    0,                             /*0x0034: Reserved*/
    (uint32_t*)&PendSV_Handler, /*0x0038: PendSV Handler*/
    (uint32_t*)&SysTick_Handler, /*0x003C: SysTick Handler*/
    /*Interrupt (IRQ)*/
    (uint32_t*)&WWDG_IRQHandler,
    (uint32_t*)&PVD_IRQHandler,
    (uint32_t*)&TAMPER_IRQHandler,
    (uint32_t*)&RTC_IRQHandler,
    (uint32_t*)&FLASH_IRQHandler,
    (uint32_t*)&RCC_IRQHandler,
    (uint32_t*)&EXTI0_IRQHandler,
    (uint32_t*)&EXTI1_IRQHandler,
    (uint32_t*)&EXTI2_IRQHandler,
    (uint32_t*)&EXTI3_IRQHandler,
    (uint32_t*)&EXTI4_IRQHandler,
    (uint32_t*)&DMA1_Channel1_IRQHandler,
    (uint32_t*)&DMA1_Channel2_IRQHandler,
    (uint32_t*)&DMA1_Channel3_IRQHandler,
    (uint32_t*)&DMA1_Channel4_IRQHandler,
    (uint32_t*)&DMA1_Channel5_IRQHandler,
    (uint32_t*)&DMA1_Channel6_IRQHandler,
    (uint32_t*)&DMA1_Channel7_IRQHandler,
    (uint32_t*)&ADC1_2_IRQHandler,
    (uint32_t*)&USB_HP_CAN1_TX_IRQHandler,
    (uint32_t*)&USB_LP_CAN1_RX0_IRQHandler,
    (uint32_t*)&CAN1_RX1_IRQHandler,
    (uint32_t*)&CAN1_SCE_IRQHandler,
    (uint32_t*)&EXTI9_5_IRQHandler,
    (uint32_t*)&TIM1_BRK_IRQHandler,
    (uint32_t*)&TIM1_UP_IRQHandler,
    (uint32_t*)&TIM1_TRG_COM_IRQHandler,
    (uint32_t*)&TIM1_CC_IRQHandler,
    (uint32_t*)&TIM2_IRQHandler,
    (uint32_t*)&TIM3_IRQHandler,
    (uint32_t*)&TIM4_IRQHandler,
    (uint32_t*)&I2C1_EV_IRQHandler,
    (uint32_t*)&I2C1_ER_IRQHandler,
    (uint32_t*)&I2C2_EV_IRQHandler,
    (uint32_t*)&I2C2_ER_IRQHandler,
    (uint32_t*)&SPI1_IRQHandler,
    (uint32_t*)&SPI2_IRQHandler,
    (uint32_t*)&USART1_IRQHandler,
    (uint32_t*)&USART2_IRQHandler,
    (uint32_t*)&USART3_IRQHandler,
    (uint32_t*)&EXTI15_10_IRQHandler,
    (uint32_t*)&RTC_Alarm_IRQHandler,
    (uint32_t*)&USBWakeUp_IRQHandler,
};
void Default_Handler(void)
{
    while (1)
    {
    }
}
void Reset_Handler(void)
{
    uint32_t* pStart = &_sidata; /*con trỏ đến vùng dữ liệu trên Flash*/
    uint32_t* pEnd = &_sdata; /*con trỏ đến vùng dữ liệu trên SRAM*/
    while(pEnd < &_edata) /*con trỏ pEnd đến mốc kết thúc vùng .data trên SRAM thì thoát vòng lặp*/
    {
        *pEnd = *pStart; /*copy dữ liệu từ Flash sang SRAM*/
        pStart++; /*nhích con trỏ lên 4 byte*/
        pEnd++; /*nhích con trỏ lên 4 byte*/
    }
    uint32_t* pBss = &_sbss;
    while(pBss < &_ebss) /*con trỏ pBss đến mốc kết thúc vùng .bss trên SRAM thì thoát vòng lặp*/
    {
        *pBss = 0; /*gán giá trị 0 cho vùng .bss trên SRAM*/
        pBss++; /*nhích con trỏ lên 4 byte*/
    }
    main();
    while(1)
    {
    }
}