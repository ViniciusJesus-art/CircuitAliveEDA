/* HAL DAC electrical fixture; SPDX-License-Identifier: GPL-3.0-or-later */
#include "stm32f4xx_hal.h"
void TestDMAIRQ(void) {}
void TestIO(void)
{
    GPIO_InitTypeDef pin={0};pin.Pin=GPIO_PIN_4;pin.Mode=GPIO_MODE_ANALOG;pin.Pull=GPIO_NOPULL;HAL_GPIO_Init(GPIOA,&pin);
    __HAL_RCC_DAC_CLK_ENABLE();DAC_HandleTypeDef dac={0};dac.Instance=DAC;HAL_DAC_Init(&dac);
    DAC_ChannelConfTypeDef channel={0};channel.DAC_Trigger=DAC_TRIGGER_NONE;channel.DAC_OutputBuffer=DAC_OUTPUTBUFFER_ENABLE;
    HAL_DAC_ConfigChannel(&dac,&channel,DAC_CHANNEL_1);HAL_DAC_SetValue(&dac,DAC_CHANNEL_1,DAC_ALIGN_12B_R,1024);HAL_DAC_Start(&dac,DAC_CHANNEL_1);
    for(;;){HAL_Delay(1);HAL_DAC_SetValue(&dac,DAC_CHANNEL_1,DAC_ALIGN_12B_R,3072);HAL_Delay(1);HAL_DAC_SetValue(&dac,DAC_CHANNEL_1,DAC_ALIGN_12B_R,1024);}
}
