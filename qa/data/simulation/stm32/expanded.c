/* Real ST HAL integration fixture for shared F427 controllers.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "stm32f4xx_hal.h"
#include <stdint.h>
#define RESULT ((volatile uint32_t *)0x20001000)
static void failed(uint32_t code){RESULT[0]=0xbad00000|code;for(;;)__WFI();}
__attribute__((naked)) void TestMemoryFault(void)
{
    __asm volatile("mrs r0,msp\nldr r1,[r0,#24]\nadds r1,#2\nstr r1,[r0,#24]\n"
                   "ldr r1,=0x20001008\nldr r2,=0xe000ed28\nldr r2,[r2]\nstr r2,[r1]\nbx lr");
}
void TestExpanded(void)
{
    if(__HAL_PWR_GET_FLAG(PWR_FLAG_SB)){
        RESULT[4]=0x5bf00001;__HAL_PWR_CLEAR_FLAG(PWR_FLAG_SB);for(;;)__WFI();
    }
    CAN_HandleTypeDef can={0};can.Instance=CAN1;
    __HAL_RCC_CAN1_CLK_ENABLE();can.Init.Prescaler=4;can.Init.Mode=CAN_MODE_LOOPBACK;
    can.Init.SyncJumpWidth=CAN_SJW_1TQ;can.Init.TimeSeg1=CAN_BS1_8TQ;can.Init.TimeSeg2=CAN_BS2_3TQ;
    if(HAL_CAN_Init(&can)!=HAL_OK)failed(1);
    CAN_FilterTypeDef filter={0};filter.FilterBank=0;filter.FilterMode=CAN_FILTERMODE_IDMASK;
    filter.FilterScale=CAN_FILTERSCALE_32BIT;filter.FilterFIFOAssignment=CAN_RX_FIFO0;
    filter.FilterActivation=ENABLE;filter.SlaveStartFilterBank=14;
    if(HAL_CAN_ConfigFilter(&can,&filter)!=HAL_OK||HAL_CAN_Start(&can)!=HAL_OK)failed(2);
    CAN_TxHeaderTypeDef header={0};header.StdId=0x321;header.IDE=CAN_ID_STD;header.RTR=CAN_RTR_DATA;header.DLC=4;
    uint8_t bytes[8]={1,2,3,4},received[8]={0};uint32_t mailbox;
    if(HAL_CAN_AddTxMessage(&can,&header,bytes,&mailbox)!=HAL_OK)failed(3);
    uint32_t start=HAL_GetTick();while(!HAL_CAN_GetRxFifoFillLevel(&can,CAN_RX_FIFO0))if(HAL_GetTick()-start>20)failed(4);
    CAN_RxHeaderTypeDef rx={0};
    if(HAL_CAN_GetRxMessage(&can,CAN_RX_FIFO0,&rx,received)!=HAL_OK||rx.StdId!=0x321||received[3]!=4)failed(5);
    RESULT[0]=0xca043201;
    __HAL_RCC_DMA2D_CLK_ENABLE();DMA2D_HandleTypeDef gpu={0};gpu.Instance=DMA2D;
    gpu.Init.Mode=DMA2D_R2M;gpu.Init.ColorMode=DMA2D_OUTPUT_RGB565;gpu.Init.OutputOffset=0;
    if(HAL_DMA2D_Init(&gpu)!=HAL_OK||HAL_DMA2D_Start(&gpu,0xffff0000,0x20001400,4,2)!=HAL_OK||HAL_DMA2D_PollForTransfer(&gpu,20)!=HAL_OK)failed(6);
    RESULT[1]=*(volatile uint16_t *)0x20001400;
    HAL_MPU_Disable();MPU_Region_InitTypeDef region={0};region.Enable=MPU_REGION_ENABLE;region.Number=MPU_REGION_NUMBER0;
    region.BaseAddress=0x20001800;region.Size=MPU_REGION_SIZE_32B;region.AccessPermission=MPU_REGION_PRIV_RO;
    region.DisableExec=MPU_INSTRUCTION_ACCESS_DISABLE;HAL_MPU_ConfigRegion(&region);HAL_MPU_Enable(MPU_PRIVILEGED_DEFAULT);
    SCB->SHCSR|=SCB_SHCSR_MEMFAULTENA_Msk;
    __asm volatile("ldr r1,=0x20001800\nmovs r0,#1\nstr r0,[r1]":::"r0","r1","memory");
    if(!(RESULT[2]&SCB_CFSR_DACCVIOL_Msk))failed(7);HAL_MPU_Disable();
    /* Stop must hold SysTick/APB timers until the externally driven PA0 edge. */
    SysTick->CTRL=0;TIM2->DIER=0;HAL_GPIO_WritePin(GPIOB,GPIO_PIN_5,GPIO_PIN_RESET);
    HAL_PWR_EnterSTOPMode(PWR_MAINREGULATOR_ON,PWR_STOPENTRY_WFI);
    RESULT[3]=0x600dcafe;HAL_GPIO_WritePin(GPIOB,GPIO_PIN_5,GPIO_PIN_SET);
    while(HAL_GPIO_ReadPin(GPIOA,GPIO_PIN_0)!=GPIO_PIN_RESET){}
    HAL_PWR_EnableWakeUpPin(PWR_WAKEUP_PIN1);HAL_PWR_EnterSTANDBYMode();
}
