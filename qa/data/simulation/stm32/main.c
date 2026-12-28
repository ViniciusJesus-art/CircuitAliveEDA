/* Real HAL firmware used by the STM32 runtime regression tests.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifdef STM32F103xB
#include "stm32f1xx_hal.h"
#else
#include "stm32f4xx_hal.h"
#endif
#include <stdint.h>
extern uint32_t _estack, _sidata, _sdata, _edata, _sbss, _ebss;
void Reset_Handler(void);
#ifdef TEST_EXPANDED
void TestExpanded(void);
void TestMemoryFault(void);
#endif
#ifdef TEST_IO
void TestIO(void);
void TestDMAIRQ(void);
volatile float irq_float;
#endif
void SysTick_Handler(void) {
    HAL_IncTick();
#if defined(TEST_IO) && !defined(STM32F103xB)
    irq_float += 0.5f;
#endif
}
void TIM2_IRQHandler(void)
{
    TIM2->SR &= ~TIM_SR_UIF;
    HAL_GPIO_TogglePin(GPIOB,GPIO_PIN_7);
}
void EXTI0_IRQHandler(void)
{
    EXTI->PR=1;
    HAL_GPIO_TogglePin(GPIOB,GPIO_PIN_6);
}
static void Default_Handler(void) { for(;;){} }
__attribute__((section(".isr_vector"),used))
void (*const vectors[107])(void) = {
    [0]=(void (*)(void))&_estack, [1]=Reset_Handler,
    [2 ... 14]=Default_Handler, [15]=SysTick_Handler,
    [16 ... 106]=Default_Handler,
    [22]=EXTI0_IRQHandler, [44]=TIM2_IRQHandler,
#ifdef TEST_EXPANDED
    [4]=TestMemoryFault,
#endif
#ifdef TEST_IO
#ifdef STM32F103xB
    [27]=TestDMAIRQ
#else
    [72]=TestDMAIRQ
#endif
#endif
};
/* Exercise the ELF Flash load address for an SRAM .data segment. */
volatile uint32_t initialized_marker=0x12345678;
volatile uint32_t boot_ok;
static int main(void)
{
    HAL_Init();
    RCC_OscInitTypeDef osc={0};
    osc.OscillatorType=RCC_OSCILLATORTYPE_HSE;
    osc.HSEState=RCC_HSE_ON;
    osc.PLL.PLLState=RCC_PLL_ON;
    osc.PLL.PLLSource=RCC_PLLSOURCE_HSE;
#ifdef STM32F103xB
    osc.HSEPredivValue=RCC_HSE_PREDIV_DIV1;
    osc.PLL.PLLMUL=RCC_PLL_MUL9;
#else
    __HAL_RCC_PWR_CLK_ENABLE();
    __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);
    osc.PLL.PLLM=8; osc.PLL.PLLN=336; osc.PLL.PLLP=RCC_PLLP_DIV2; osc.PLL.PLLQ=7;
#endif
    if(HAL_RCC_OscConfig(&osc)!=HAL_OK)for(;;){}
    RCC_ClkInitTypeDef clock={0};
    clock.ClockType=RCC_CLOCKTYPE_SYSCLK|RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
    clock.SYSCLKSource=RCC_SYSCLKSOURCE_PLLCLK; clock.AHBCLKDivider=RCC_SYSCLK_DIV1;
    clock.APB1CLKDivider=RCC_HCLK_DIV2; clock.APB2CLKDivider=RCC_HCLK_DIV1;
#ifndef STM32F103xB
    clock.APB1CLKDivider=RCC_HCLK_DIV4; clock.APB2CLKDivider=RCC_HCLK_DIV2;
#endif
    if(HAL_RCC_ClockConfig(&clock,
#ifdef STM32F103xB
        FLASH_LATENCY_2
#else
        FLASH_LATENCY_5
#endif
    )!=HAL_OK)for(;;){}
    __HAL_RCC_GPIOA_CLK_ENABLE(); __HAL_RCC_GPIOB_CLK_ENABLE(); __HAL_RCC_GPIOC_CLK_ENABLE();
    GPIO_InitTypeDef gpio={0};
    gpio.Pin=GPIO_PIN_13; gpio.Mode=GPIO_MODE_OUTPUT_PP; gpio.Speed=GPIO_SPEED_FREQ_LOW;
    HAL_GPIO_Init(GPIOC,&gpio);
    gpio.Pin=GPIO_PIN_5|GPIO_PIN_6|GPIO_PIN_7; HAL_GPIO_Init(GPIOB,&gpio);
    gpio.Pin=GPIO_PIN_0; gpio.Mode=GPIO_MODE_IT_RISING_FALLING; gpio.Pull=GPIO_PULLDOWN;
    HAL_GPIO_Init(GPIOA,&gpio);
    HAL_NVIC_SetPriority(EXTI0_IRQn,5,0); HAL_NVIC_EnableIRQ(EXTI0_IRQn);
    __HAL_RCC_TIM2_CLK_ENABLE();
#ifdef STM32F103xB
    TIM2->PSC=71;
#else
    TIM2->PSC=83;
#endif
    TIM2->ARR=999; TIM2->EGR=TIM_EGR_UG; TIM2->SR=0; TIM2->DIER=TIM_DIER_UIE;
    HAL_NVIC_SetPriority(TIM2_IRQn,6,0); HAL_NVIC_EnableIRQ(TIM2_IRQn);
    TIM2->CR1=TIM_CR1_CEN;
    boot_ok=initialized_marker;
#ifdef TEST_EXPANDED
    TestExpanded();for(;;)__WFI();
#endif
#ifdef TEST_IO
    TestIO();
    for(;;)__WFI();
#endif
    for(;;){
        HAL_GPIO_WritePin(GPIOB,GPIO_PIN_5,HAL_GPIO_ReadPin(GPIOA,GPIO_PIN_0));
        HAL_GPIO_TogglePin(GPIOC,GPIO_PIN_13);
        HAL_Delay(1);
    }
}
void Reset_Handler(void)
{
    uint32_t *source=&_sidata;
    for(uint32_t *p=&_sdata;p<&_edata;) *p++=*source++;
    for(uint32_t *p=&_sbss;p<&_ebss;) *p++=0;
    SystemInit(); main(); for(;;){}
}
void *memset(void *target,int value,unsigned size)
{
    unsigned char *p=target; while(size--)*p++=(unsigned char)value;return target;
}
