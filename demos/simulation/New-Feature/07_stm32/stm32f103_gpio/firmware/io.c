/* HAL peripheral integration firmware; SPDX-License-Identifier: GPL-3.0-or-later */
#ifdef STM32F103xB
#include "stm32f1xx_hal.h"
#else
#include "stm32f4xx_hal.h"
#endif
static UART_HandleTypeDef uart;
static SPI_HandleTypeDef spi;
static ADC_HandleTypeDef adc;
static DMA_HandleTypeDef dma;
static TIM_HandleTypeDef timer;
static volatile uint32_t samples[2];
static volatile unsigned complete;
volatile float test_float_a=1.5f,test_float_b=2.25f,test_float_result;
void TestDMAIRQ(void) { HAL_DMA_IRQHandler(&dma); }
void HAL_ADC_ConvCpltCallback(ADC_HandleTypeDef *handle) { (void)handle; complete=1; }
static void output(unsigned pin,unsigned value) { HAL_GPIO_WritePin(GPIOB,pin,value?GPIO_PIN_SET:GPIO_PIN_RESET); }
void TestIO(void)
{
    GPIO_InitTypeDef g={0};g.Pin=GPIO_PIN_8|GPIO_PIN_9|GPIO_PIN_10|GPIO_PIN_11;g.Mode=GPIO_MODE_OUTPUT_PP;g.Speed=GPIO_SPEED_FREQ_HIGH;
    HAL_GPIO_Init(GPIOB,&g);
    if(HAL_GPIO_LockPin(GPIOB,g.Pin)!=HAL_OK)for(;;){}
    // A locked output must ignore later configuration writes, while BSRR works.
    g.Mode=GPIO_MODE_INPUT;HAL_GPIO_Init(GPIOB,&g);
    __HAL_RCC_USART1_CLK_ENABLE(); __HAL_RCC_SPI1_CLK_ENABLE(); __HAL_RCC_ADC1_CLK_ENABLE(); __HAL_RCC_TIM1_CLK_ENABLE();
    g.Pin=GPIO_PIN_9|GPIO_PIN_5|GPIO_PIN_7|GPIO_PIN_8;g.Mode=GPIO_MODE_AF_PP;
#ifdef STM32F103xB
    HAL_GPIO_Init(GPIOA,&g);
    g.Pin=GPIO_PIN_10|GPIO_PIN_6;g.Mode=GPIO_MODE_INPUT;g.Pull=GPIO_NOPULL;HAL_GPIO_Init(GPIOA,&g);
    g.Pin=GPIO_PIN_4;g.Mode=GPIO_MODE_OUTPUT_PP;HAL_GPIO_Init(GPIOA,&g);HAL_GPIO_WritePin(GPIOA,GPIO_PIN_4,GPIO_PIN_SET);
    RCC_PeriphCLKInitTypeDef peripheral={0};peripheral.PeriphClockSelection=RCC_PERIPHCLK_ADC;peripheral.AdcClockSelection=RCC_ADCPCLK2_DIV6;HAL_RCCEx_PeriphCLKConfig(&peripheral);
#else
    g.Pin=GPIO_PIN_9|GPIO_PIN_10;g.Alternate=GPIO_AF7_USART1;HAL_GPIO_Init(GPIOA,&g);
    g.Pin=GPIO_PIN_4|GPIO_PIN_5|GPIO_PIN_6|GPIO_PIN_7;g.Alternate=GPIO_AF5_SPI1;HAL_GPIO_Init(GPIOA,&g);
    g.Pin=GPIO_PIN_8;g.Alternate=GPIO_AF1_TIM1;HAL_GPIO_Init(GPIOA,&g);
#endif
    g.Pin=GPIO_PIN_0|GPIO_PIN_1;g.Mode=GPIO_MODE_ANALOG;g.Pull=GPIO_NOPULL;HAL_GPIO_Init(GPIOA,&g);
    uart.Instance=USART1;uart.Init.BaudRate=115200;uart.Init.WordLength=UART_WORDLENGTH_8B;uart.Init.StopBits=UART_STOPBITS_1;
    uart.Init.Parity=UART_PARITY_NONE;uart.Init.Mode=UART_MODE_TX_RX;uart.Init.HwFlowCtl=UART_HWCONTROL_NONE;uart.Init.OverSampling=UART_OVERSAMPLING_16;
    HAL_UART_Init(&uart);
    spi.Instance=SPI1;
#ifdef STM32F103xB
    spi.Init.Mode=SPI_MODE_MASTER;spi.Init.NSS=SPI_NSS_SOFT;
#else
    spi.Init.Mode=SPI_MODE_SLAVE;spi.Init.NSS=SPI_NSS_HARD_INPUT;
#endif
    spi.Init.Direction=SPI_DIRECTION_2LINES;spi.Init.DataSize=SPI_DATASIZE_8BIT;spi.Init.CLKPolarity=SPI_POLARITY_LOW;
    spi.Init.CLKPhase=SPI_PHASE_1EDGE;spi.Init.BaudRatePrescaler=SPI_BAUDRATEPRESCALER_256;spi.Init.FirstBit=SPI_FIRSTBIT_MSB;
    spi.Init.TIMode=SPI_TIMODE_DISABLE;spi.Init.CRCCalculation=SPI_CRCCALCULATION_DISABLE;spi.Init.CRCPolynomial=7;HAL_SPI_Init(&spi);
    HAL_Delay(2);
#ifdef STM32F103xB
    uint8_t tx=0xa5,rx=0;
#else
    uint8_t tx=0x69,rx=0;
#endif
    HAL_UART_Transmit(&uart,&tx,1,10);
    if(HAL_UART_Receive(&uart,&rx,1,10)==HAL_OK&&rx==(uint8_t)(tx^0xcc))output(GPIO_PIN_8,1);
    rx=0;
#ifdef STM32F103xB
    HAL_Delay(2);HAL_GPIO_WritePin(GPIOA,GPIO_PIN_4,GPIO_PIN_RESET);
#endif
    if(HAL_SPI_TransmitReceive(&spi,&tx,&rx,1,20)==HAL_OK&&rx==(uint8_t)(tx^0xcc))output(GPIO_PIN_9,1);
#ifdef STM32F103xB
    HAL_GPIO_WritePin(GPIOA,GPIO_PIN_4,GPIO_PIN_SET);
    __HAL_RCC_DMA1_CLK_ENABLE();dma.Instance=DMA1_Channel1;
#else
    __HAL_RCC_DMA2_CLK_ENABLE();dma.Instance=DMA2_Stream0;dma.Init.Channel=DMA_CHANNEL_0;dma.Init.FIFOMode=DMA_FIFOMODE_DISABLE;
#endif
    dma.Init.Direction=DMA_PERIPH_TO_MEMORY;dma.Init.PeriphInc=DMA_PINC_DISABLE;dma.Init.MemInc=DMA_MINC_ENABLE;
    dma.Init.PeriphDataAlignment=DMA_PDATAALIGN_WORD;dma.Init.MemDataAlignment=DMA_MDATAALIGN_WORD;
    dma.Init.Mode=DMA_NORMAL;dma.Init.Priority=DMA_PRIORITY_HIGH;HAL_DMA_Init(&dma);__HAL_LINKDMA(&adc,DMA_Handle,dma);
#ifdef STM32F103xB
    HAL_NVIC_EnableIRQ(DMA1_Channel1_IRQn);
#else
    HAL_NVIC_EnableIRQ(DMA2_Stream0_IRQn);
#endif
    adc.Instance=ADC1;adc.Init.ScanConvMode=ENABLE;adc.Init.ContinuousConvMode=DISABLE;adc.Init.DiscontinuousConvMode=DISABLE;
    adc.Init.ExternalTrigConv=ADC_SOFTWARE_START;adc.Init.DataAlign=ADC_DATAALIGN_RIGHT;adc.Init.NbrOfConversion=2;
#ifndef STM32F103xB
    adc.Init.ClockPrescaler=ADC_CLOCK_SYNC_PCLK_DIV4;adc.Init.Resolution=ADC_RESOLUTION_12B;adc.Init.ExternalTrigConvEdge=ADC_EXTERNALTRIGCONVEDGE_NONE;
    adc.Init.DMAContinuousRequests=DISABLE;adc.Init.EOCSelection=ADC_EOC_SINGLE_CONV;
#endif
    HAL_ADC_Init(&adc);
#ifdef STM32F103xB
    HAL_ADCEx_Calibration_Start(&adc);
#endif
    ADC_ChannelConfTypeDef channel={0};channel.Channel=ADC_CHANNEL_0;channel.Rank=1;
#ifdef STM32F103xB
    channel.SamplingTime=ADC_SAMPLETIME_55CYCLES_5;
#else
    channel.SamplingTime=ADC_SAMPLETIME_56CYCLES;
#endif
    HAL_ADC_ConfigChannel(&adc,&channel);channel.Channel=ADC_CHANNEL_1;channel.Rank=2;HAL_ADC_ConfigChannel(&adc,&channel);
    HAL_ADC_Start_DMA(&adc,(uint32_t *)samples,2);
    uint32_t start=HAL_GetTick();while(!complete&&HAL_GetTick()-start<10){}
    if(complete&&samples[0]>=2047&&samples[0]<=2048&&samples[1]>=1023&&samples[1]<=1024)output(GPIO_PIN_10,1);
    timer.Instance=TIM1;
#ifdef STM32F103xB
    timer.Init.Prescaler=71;
#else
    timer.Init.Prescaler=167;
#endif
    timer.Init.CounterMode=TIM_COUNTERMODE_UP;timer.Init.Period=999;timer.Init.ClockDivision=TIM_CLOCKDIVISION_DIV1;timer.Init.RepetitionCounter=0;
    HAL_TIM_PWM_Init(&timer);TIM_OC_InitTypeDef pwm={0};pwm.OCMode=TIM_OCMODE_PWM1;pwm.Pulse=250;
    pwm.OCPolarity=TIM_OCPOLARITY_HIGH;pwm.OCNPolarity=TIM_OCNPOLARITY_HIGH;HAL_TIM_PWM_ConfigChannel(&timer,&pwm,TIM_CHANNEL_1);HAL_TIM_PWM_Start(&timer,TIM_CHANNEL_1);
#ifndef STM32F103xB
    float f=test_float_a*test_float_b+3.25f;test_float_result=f/2.f;
    if(test_float_result==3.3125f)output(GPIO_PIN_11,1);
#endif
}
