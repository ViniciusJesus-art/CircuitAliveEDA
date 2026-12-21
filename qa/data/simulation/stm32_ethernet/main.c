/* Real STM32F427 HAL ETH + lwIP TCP/IP firmware. Static IP 10.0.2.15/24,
 * HTTP TCP/80, binary UDP echo/7, ICMP. No simulator-specific calls.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "stm32f4xx_hal.h"
#include "lwip/init.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "lwip/udp.h"
#include "lwip/timeouts.h"
#include "lwip/etharp.h"
#include "netif/ethernet.h"
#include <stdint.h>
#include <stddef.h>
void* memset(void* p,int v,size_t n){uint8_t* b=p;for(size_t i=0;i<n;i++)b[i]=v;return p;}
void* memcpy(void* p,const void* s,size_t n){uint8_t* b=p;const uint8_t* a=s;for(size_t i=0;i<n;i++)b[i]=a[i];return p;}
void* memmove(void* p,const void* s,size_t n){uint8_t* b=p;const uint8_t* a=s;if(b<a)for(size_t i=0;i<n;i++)b[i]=a[i];else while(n){n--;b[n]=a[n];}return p;}
int memcmp(const void* p,const void* q,size_t n){const uint8_t* a=p,*b=q;for(size_t i=0;i<n;i++)if(a[i]!=b[i])return a[i]-b[i];return 0;}
size_t strlen(const char* s){size_t n=0;while(s[n])n++;return n;}
int strncmp(const char* a,const char* b,size_t n){while(n--){if(*a!=*b)return (unsigned char)*a-(unsigned char)*b;if(!*a)return 0;a++;b++;}return 0;}
int strcmp(const char* a,const char* b){while(*a&&*a==*b){a++;b++;}return (unsigned char)*a-(unsigned char)*b;}
extern uint32_t _estack,_sidata,_sdata,_edata,_sbss,_ebss;
volatile uint32_t ready,asserted,received_packets,phy_id,irq_count;
ETH_HandleTypeDef eth;static struct netif network;
static ETH_DMADescTypeDef txdesc[ETH_TX_DESC_CNT],rxdesc[ETH_RX_DESC_CNT];
static struct{uint32_t used;uint8_t bytes[1536];}pool[8];
static uint8_t rxframe[1536],txframe[1536];static uint16_t rxlength;
static uint8_t mac[6]={0x02,0xca,0xfe,0x00,0x00,0x01};
void firmware_assert(void){asserted=1;for(;;)__WFI();}
void SysTick_Handler(void){HAL_IncTick();}
void HAL_Delay(uint32_t n){uint32_t start=HAL_GetTick();while(HAL_GetTick()-start<n)__WFI();}
uint32_t sys_now(void){return HAL_GetTick();}
void ETH_IRQHandler(void){irq_count++;HAL_ETH_IRQHandler(&eth);}
void HAL_ETH_MspInit(ETH_HandleTypeDef* handle)
{
    (void)handle;__HAL_RCC_GPIOA_CLK_ENABLE();__HAL_RCC_GPIOB_CLK_ENABLE();__HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_SYSCFG_CLK_ENABLE();__HAL_RCC_ETH_CLK_ENABLE();
    GPIO_InitTypeDef p={0};p.Mode=GPIO_MODE_AF_PP;p.Pull=GPIO_NOPULL;p.Speed=GPIO_SPEED_FREQ_VERY_HIGH;p.Alternate=GPIO_AF11_ETH;
    p.Pin=GPIO_PIN_1|GPIO_PIN_2|GPIO_PIN_7;HAL_GPIO_Init(GPIOA,&p);
    p.Pin=GPIO_PIN_11|GPIO_PIN_12|GPIO_PIN_13;HAL_GPIO_Init(GPIOB,&p);
    p.Pin=GPIO_PIN_1|GPIO_PIN_4|GPIO_PIN_5;HAL_GPIO_Init(GPIOC,&p);
    HAL_NVIC_SetPriority(ETH_IRQn,1,0);HAL_NVIC_EnableIRQ(ETH_IRQn);
}
void HAL_ETH_RxAllocateCallback(uint8_t** buffer){*buffer=0;for(unsigned i=0;i<8;i++)if(!pool[i].used){pool[i].used=1;*buffer=pool[i].bytes;return;}}
void HAL_ETH_RxLinkCallback(void** start,void** end,uint8_t* bytes,uint16_t length)
{
    if(!*start)rxlength=0;
    if(rxlength+length<=sizeof(rxframe)){memcpy(rxframe+rxlength,bytes,length);rxlength+=length;}
    *start=*end=rxframe;for(unsigned i=0;i<8;i++)if(pool[i].bytes==bytes)pool[i].used=0;
}
static err_t output(struct netif* netif,struct pbuf* p)
{
    (void)netif;if(p->tot_len>sizeof(txframe))return ERR_BUF;
    pbuf_copy_partial(p,txframe,p->tot_len,0);
    ETH_BufferTypeDef buffer={txframe,p->tot_len,0};ETH_TxPacketConfigTypeDef packet={0};
    packet.Attributes=ETH_TX_PACKETS_FEATURES_CSUM|ETH_TX_PACKETS_FEATURES_CRCPAD;
    packet.ChecksumCtrl=ETH_CHECKSUM_IPHDR_PAYLOAD_INSERT_PHDR_CALC;packet.CRCPadCtrl=ETH_CRC_PAD_INSERT;
    packet.Length=p->tot_len;packet.TxBuffer=&buffer;packet.pData=txframe;
    const HAL_StatusTypeDef result=HAL_ETH_Transmit(&eth,&packet,50);HAL_ETH_ReleaseTxPacket(&eth);
    return result==HAL_OK?ERR_OK:ERR_IF;
}
static err_t initialize(struct netif* n)
{
    n->name[0]='e';n->name[1]='n';n->output=etharp_output;n->linkoutput=output;n->hwaddr_len=6;memcpy(n->hwaddr,mac,6);
    n->mtu=1500;n->flags=NETIF_FLAG_BROADCAST|NETIF_FLAG_ETHARP|NETIF_FLAG_LINK_UP;return ERR_OK;
}
static const char response[]="HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: 34\r\nConnection: close\r\n\r\nCircuitAlive STM32F427 lwIP HTTP\r\n";
static err_t receive_http(void* arg,struct tcp_pcb* pcb,struct pbuf* p,err_t error)
{
    (void)arg;if(!p){tcp_close(pcb);return ERR_OK;}if(error!=ERR_OK){pbuf_free(p);return error;}
    tcp_recved(pcb,p->tot_len);pbuf_free(p);
    if(tcp_write(pcb,response,sizeof(response)-1,TCP_WRITE_FLAG_COPY)==ERR_OK){tcp_output(pcb);tcp_close(pcb);}return ERR_OK;
}
static err_t accept_http(void* arg,struct tcp_pcb* pcb,err_t error){(void)arg;(void)error;tcp_recv(pcb,receive_http);return ERR_OK;}
static void echo_udp(void* arg,struct udp_pcb* pcb,struct pbuf* p,const ip_addr_t* address,u16_t port)
{(void)arg;udp_sendto(pcb,p,address,port);pbuf_free(p);}
static void Clock(void)
{
    RCC_OscInitTypeDef osc={0};RCC_ClkInitTypeDef clk={0};__HAL_RCC_PWR_CLK_ENABLE();__HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);
    osc.OscillatorType=RCC_OSCILLATORTYPE_HSE;osc.HSEState=RCC_HSE_ON;osc.PLL.PLLState=RCC_PLL_ON;osc.PLL.PLLSource=RCC_PLLSOURCE_HSE;
    osc.PLL.PLLM=8;osc.PLL.PLLN=336;osc.PLL.PLLP=RCC_PLLP_DIV2;osc.PLL.PLLQ=7;HAL_RCC_OscConfig(&osc);
    clk.ClockType=RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK|RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;clk.SYSCLKSource=RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider=RCC_SYSCLK_DIV1;clk.APB1CLKDivider=RCC_HCLK_DIV4;clk.APB2CLKDivider=RCC_HCLK_DIV2;HAL_RCC_ClockConfig(&clk,FLASH_LATENCY_5);
}
void Reset_Handler(void)
{
    uint32_t* source=&_sidata;for(uint32_t* p=&_sdata;p<&_edata;p++)*p=*source++;for(uint32_t* p=&_sbss;p<&_ebss;p++)*p=0;
    SystemInit();HAL_Init();Clock();eth.Instance=ETH;eth.Init.MACAddr=mac;eth.Init.MediaInterface=HAL_ETH_RMII_MODE;
    eth.Init.TxDesc=txdesc;eth.Init.RxDesc=rxdesc;eth.Init.RxBuffLen=1536;
    if(HAL_ETH_Init(&eth)!=HAL_OK)firmware_assert();HAL_ETH_ReadPHYRegister(&eth,0,2,(uint32_t*)&phy_id);
    lwip_init();ip4_addr_t address,mask,gateway;IP4_ADDR(&address,10,0,2,15);IP4_ADDR(&mask,255,255,255,0);IP4_ADDR(&gateway,10,0,2,2);
    netif_add(&network,&address,&mask,&gateway,0,initialize,ethernet_input);netif_set_default(&network);netif_set_up(&network);
    struct tcp_pcb* server=tcp_new();tcp_bind(server,IP_ADDR_ANY,80);server=tcp_listen(server);tcp_accept(server,accept_http);
    struct udp_pcb* udp=udp_new();udp_bind(udp,IP_ADDR_ANY,7);udp_recv(udp,echo_udp,0);
    if(HAL_ETH_Start_IT(&eth)!=HAL_OK)firmware_assert();ready=1;
    for(;;){void* packet=0;while(HAL_ETH_ReadData(&eth,&packet)==HAL_OK){received_packets++;struct pbuf* p=pbuf_alloc(PBUF_RAW,rxlength,PBUF_POOL);
            if(p){pbuf_take(p,packet,rxlength);if(network.input(p,&network)!=ERR_OK)pbuf_free(p);}}
        sys_check_timeouts();__WFI();}
}
static void Default_Handler(void){firmware_assert();}
__attribute__((section(".isr_vector"),used))void(*const vectors[107])(void)={
    [0]=(void(*)(void))&_estack,[1]=Reset_Handler,[2 ... 14]=Default_Handler,[15]=SysTick_Handler,[16 ... 106]=Default_Handler,[16+61]=ETH_IRQHandler};
