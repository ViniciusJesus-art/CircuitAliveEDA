/* USB CDC echo firmware using the official ST HAL PCD driver, without simulator
 * hooks. Buildable for STM32F103xB or STM32F427xx. SPDX-License-Identifier: GPL-3.0-or-later */
#ifdef STM32F103xB
#include "stm32f1xx_hal.h"
#else
#include "stm32f4xx_hal.h"
#endif
#include <stdint.h>
#include <stddef.h>
void* memset(void* pointer,int value,size_t size){uint8_t* p=pointer;for(size_t i=0;i<size;i++)p[i]=(uint8_t)value;return pointer;}
extern uint32_t _estack,_sidata,_sdata,_edata,_sbss,_ebss;
PCD_HandleTypeDef usb;
volatile uint32_t configured,setup_count,received_count;
static uint8_t receive_buffer[64],line_coding[7]={0x00,0xc2,0x01,0x00,0,0,8},control_buffer[8];
static uint8_t pending_line_coding;
static const uint8_t* control_tx;
static uint16_t control_length,control_offset,control_requested;
static const uint8_t device_descriptor[]={18,1,0,2,2,0,0,64,0x09,0x12,0x01,0xca,0,1,1,2,3,1};
static const uint8_t configuration_descriptor[]={
    9,2,67,0,2,1,0,0x80,50,
    9,4,0,0,1,2,2,1,0,
    5,0x24,0,0x10,0x01,4,0x24,2,2,5,0x24,6,0,1,5,0x24,1,0,1,
    7,5,0x82,3,8,0,16,
    9,4,1,0,2,0x0a,0,0,0,
    7,5,0x01,2,64,0,0,7,5,0x81,2,64,0,0};
static const uint8_t lang[]={4,3,0x09,0x04};
static const uint8_t manufacturer[]={26,3,'C',0,'i',0,'r',0,'c',0,'u',0,'i',0,'t',0,'A',0,'l',0,'i',0,'v',0,'e',0};
static const uint8_t product[]={28,3,'S',0,'T',0,'M',0,'3',0,'2',0,' ',0,'U',0,'S',0,'B',0,' ',0,'C',0,'D',0,'C',0};
static const uint8_t serial_number[]={10,3,'0',0,'0',0,'0',0,'1',0};
void SysTick_Handler(void){HAL_IncTick();}
void HAL_Delay(uint32_t duration){const uint32_t start=HAL_GetTick();while(HAL_GetTick()-start<duration)__WFI();}
#ifdef STM32F103xB
void USB_LP_CAN1_RX0_IRQHandler(void){HAL_PCD_IRQHandler(&usb);}
#else
void OTG_FS_IRQHandler(void){HAL_PCD_IRQHandler(&usb);}
#endif
void HAL_PCD_MspInit(PCD_HandleTypeDef* pcd)
{
    __HAL_RCC_GPIOA_CLK_ENABLE();
#ifdef STM32F103xB
    __HAL_RCC_USB_CLK_ENABLE();HAL_NVIC_SetPriority(USB_LP_CAN1_RX0_IRQn,1,0);HAL_NVIC_EnableIRQ(USB_LP_CAN1_RX0_IRQn);
#else
    __HAL_RCC_USB_OTG_FS_CLK_ENABLE();
    GPIO_InitTypeDef pin={0};pin.Pin=GPIO_PIN_11|GPIO_PIN_12;pin.Mode=GPIO_MODE_AF_PP;
    pin.Speed=GPIO_SPEED_FREQ_VERY_HIGH;pin.Alternate=GPIO_AF10_OTG_FS;HAL_GPIO_Init(GPIOA,&pin);
    HAL_NVIC_SetPriority(OTG_FS_IRQn,1,0);HAL_NVIC_EnableIRQ(OTG_FS_IRQn);
#endif
    (void)pcd;
}
void HAL_PCD_ResetCallback(PCD_HandleTypeDef* pcd)
{
    configured=0;pending_line_coding=0;
    HAL_PCD_EP_Open(pcd,0x00,64,EP_TYPE_CTRL);HAL_PCD_EP_Open(pcd,0x80,64,EP_TYPE_CTRL);
}
static void reply(PCD_HandleTypeDef* pcd,const uint8_t* bytes,uint16_t length,uint16_t requested)
{
    control_tx=bytes;control_length=length<requested?length:requested;control_requested=requested;
    const uint16_t count=control_length<64?control_length:64;control_offset=count;
    HAL_PCD_EP_Transmit(pcd,0x80,(uint8_t*)bytes,count);
}
void HAL_PCD_SetupStageCallback(PCD_HandleTypeDef* pcd)
{
    const uint8_t* s=(const uint8_t*)pcd->Setup;uint16_t value=s[2]|s[3]<<8,length=s[6]|s[7]<<8;
    setup_count++;pending_line_coding=0;
    if(s[0]==0x80&&s[1]==6){
        const uint8_t* bytes=0;uint16_t count=0;
        if(s[3]==1){bytes=device_descriptor;count=sizeof(device_descriptor);}
        if(s[3]==2){bytes=configuration_descriptor;count=sizeof(configuration_descriptor);}
        if(s[3]==3){if(s[2]==0){bytes=lang;count=sizeof(lang);}if(s[2]==1){bytes=manufacturer;count=sizeof(manufacturer);}
            if(s[2]==2){bytes=product;count=sizeof(product);}if(s[2]==3){bytes=serial_number;count=sizeof(serial_number);}}
        if(bytes){reply(pcd,bytes,count,length);return;}
    }
    if(s[0]==0&&s[1]==5){HAL_PCD_SetAddress(pcd,value&127);reply(pcd,0,0,0);return;}
    if(s[0]==0&&s[1]==9){
        configured=value;
        if(value){HAL_PCD_EP_Open(pcd,0x01,64,EP_TYPE_BULK);HAL_PCD_EP_Open(pcd,0x81,64,EP_TYPE_BULK);
            HAL_PCD_EP_Open(pcd,0x82,8,EP_TYPE_INTR);HAL_PCD_EP_Receive(pcd,0x01,receive_buffer,64);}
        reply(pcd,0,0,0);return;
    }
    if(s[0]==0x80&&s[1]==8){control_buffer[0]=configured;reply(pcd,control_buffer,1,length);return;}
    if((s[0]&0x60)==0&&s[1]==0){control_buffer[0]=control_buffer[1]=0;reply(pcd,control_buffer,2,length);return;}
    if(s[0]==0xa1&&s[1]==0x21){reply(pcd,line_coding,7,length);return;}
    if(s[0]==0x21&&s[1]==0x20&&length==7){pending_line_coding=1;HAL_PCD_EP_Receive(pcd,0,control_buffer,7);return;}
    if(s[0]==0x21&&s[1]==0x22){reply(pcd,0,0,0);return;}
    HAL_PCD_EP_SetStall(pcd,0);HAL_PCD_EP_SetStall(pcd,0x80);
}
void HAL_PCD_DataInStageCallback(PCD_HandleTypeDef* pcd,uint8_t endpoint)
{
    if(endpoint==0){
        if(control_offset<control_length){uint16_t count=control_length-control_offset;if(count>64)count=64;
            HAL_PCD_EP_Transmit(pcd,0x80,(uint8_t*)(control_tx+control_offset),count);control_offset+=count;}
        else if(control_length&&!(control_length%64)&&control_length<control_requested){control_length=0;HAL_PCD_EP_Transmit(pcd,0x80,0,0);}
        else HAL_PCD_EP_Receive(pcd,0,control_buffer,0);
    }
    if(endpoint==1)HAL_PCD_EP_Receive(pcd,1,receive_buffer,64);
}
void HAL_PCD_DataOutStageCallback(PCD_HandleTypeDef* pcd,uint8_t endpoint)
{
    if(endpoint==0&&pending_line_coding){for(unsigned i=0;i<7;i++)line_coding[i]=control_buffer[i];pending_line_coding=0;reply(pcd,0,0,0);}
    if(endpoint==1){const uint32_t count=HAL_PCD_EP_GetRxCount(pcd,1);received_count+=count;HAL_PCD_EP_Transmit(pcd,0x81,receive_buffer,count);}
}
static void Clock(void)
{
    RCC_OscInitTypeDef osc={0};RCC_ClkInitTypeDef clk={0};
    osc.OscillatorType=RCC_OSCILLATORTYPE_HSE;osc.HSEState=RCC_HSE_ON;osc.PLL.PLLState=RCC_PLL_ON;osc.PLL.PLLSource=RCC_PLLSOURCE_HSE;
#ifdef STM32F103xB
    osc.HSEPredivValue=RCC_HSE_PREDIV_DIV1;osc.PLL.PLLMUL=RCC_PLL_MUL9;
#else
    __HAL_RCC_PWR_CLK_ENABLE();__HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);
    osc.PLL.PLLM=8;osc.PLL.PLLN=336;osc.PLL.PLLP=RCC_PLLP_DIV2;osc.PLL.PLLQ=7;
#endif
    HAL_RCC_OscConfig(&osc);clk.ClockType=RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK|RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
    clk.SYSCLKSource=RCC_SYSCLKSOURCE_PLLCLK;clk.AHBCLKDivider=RCC_SYSCLK_DIV1;
#ifdef STM32F103xB
    clk.APB1CLKDivider=RCC_HCLK_DIV2;clk.APB2CLKDivider=RCC_HCLK_DIV1;HAL_RCC_ClockConfig(&clk,FLASH_LATENCY_2);
#else
    clk.APB1CLKDivider=RCC_HCLK_DIV4;clk.APB2CLKDivider=RCC_HCLK_DIV2;HAL_RCC_ClockConfig(&clk,FLASH_LATENCY_5);
#endif
}
void Reset_Handler(void)
{
    uint32_t* source=&_sidata;for(uint32_t* p=&_sdata;p<&_edata;p++)*p=*source++;
    for(uint32_t* p=&_sbss;p<&_ebss;p++)*p=0;
    SystemInit();HAL_Init();Clock();
#ifdef STM32F103xB
    usb.Instance=USB;usb.Init.dev_endpoints=8;usb.Init.speed=PCD_SPEED_FULL;
#else
    usb.Instance=USB_OTG_FS;usb.Init.dev_endpoints=4;usb.Init.speed=PCD_SPEED_FULL;
    usb.Init.phy_itface=PCD_PHY_EMBEDDED;usb.Init.vbus_sensing_enable=DISABLE;usb.Init.dma_enable=DISABLE;
#endif
    HAL_PCD_Init(&usb);
#ifdef STM32F103xB
    HAL_PCDEx_PMAConfig(&usb,0,PCD_SNG_BUF,0x40);HAL_PCDEx_PMAConfig(&usb,0x80,PCD_SNG_BUF,0x80);
    HAL_PCDEx_PMAConfig(&usb,1,PCD_SNG_BUF,0xc0);HAL_PCDEx_PMAConfig(&usb,0x81,PCD_SNG_BUF,0x100);
    HAL_PCDEx_PMAConfig(&usb,0x82,PCD_SNG_BUF,0x140);
#else
    HAL_PCDEx_SetRxFiFo(&usb,128);HAL_PCDEx_SetTxFiFo(&usb,0,64);HAL_PCDEx_SetTxFiFo(&usb,1,64);HAL_PCDEx_SetTxFiFo(&usb,2,32);
#endif
    HAL_PCD_Start(&usb);for(;;)__WFI();
}
static void Default_Handler(void){for(;;)__WFI();}
__attribute__((section(".isr_vector"),used)) void (*const vectors[107])(void)={
    [0]=(void(*)(void))&_estack,[1]=Reset_Handler,[2 ... 14]=Default_Handler,[15]=SysTick_Handler,
    [16 ... 106]=Default_Handler,
#ifdef STM32F103xB
    [36]=USB_LP_CAN1_RX0_IRQHandler
#else
    [83]=OTG_FS_IRQHandler
#endif
};
