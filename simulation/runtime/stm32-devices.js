/* Exact STM32 memory/peripheral profiles. SPDX-License-Identifier: GPL-3.0-or-later */
(function(global) {
  'use strict';
  const devices=Object.create(null);
  const routes={
    USART1:{ck:['PA8','PA8'],cts:['PA11','PA11'],rts:['PA12','PA12'],tx:['PA9','PB6'],rx:['PA10','PB7'],af:7},USART2:{ck:['PA4','PD7'],cts:['PA0','PD3'],rts:['PA1','PD4'],tx:['PA2','PD5'],rx:['PA3','PD6'],af:7},
    USART3:{ck:['PB12','PC12','PD10'],cts:['PB13','PB13','PD11'],rts:['PB14','PB14','PD12'],tx:['PB10','PC10','PD8'],rx:['PB11','PC11','PD9'],af:7},UART4:{tx:['PA0','PC10'],rx:['PA1','PC11'],af:8},
    UART5:{tx:['PC12'],rx:['PD2'],af:8},USART6:{ck:['PC8','PG7'],tx:['PC6','PG14'],rx:['PC7','PG9'],af:8},
    UART7:{tx:['PE8','PF7'],rx:['PE7','PF6'],af:8},UART8:{tx:['PE1'],rx:['PE0'],af:8},
    SPI1:{sck:['PA5','PB3'],miso:['PA6','PB4'],mosi:['PA7','PB5'],nss:['PA4','PA15'],af:5},
    SPI2:{sck:['PB13','PI1'],miso:['PB14','PC2','PI2'],mosi:['PB15','PC3','PI3'],nss:['PB12','PI0'],af:5},
    SPI3:{sck:['PB3','PC10'],miso:['PB4','PC11'],mosi:['PB5','PC12'],nss:['PA15','PA4'],af:6},
    SPI4:{sck:['PE2','PE12'],miso:['PE5','PE13'],mosi:['PE6','PE14'],nss:['PE4','PE11'],af:5},
    SPI5:{sck:['PF7','PH6'],miso:['PF8','PH7'],mosi:['PF9','PF11'],nss:['PF6','PH5'],af:5},
    SPI6:{sck:['PG13'],miso:['PG12'],mosi:['PG14'],nss:['PG8'],af:5},
    I2C1:{scl:['PB6','PB8'],sda:['PB7','PB9'],af:4},I2C2:{scl:['PB10','PF1','PH4'],sda:['PB11','PF0','PH5'],af:4},
    I2C3:{scl:['PA8','PH7'],sda:['PC9','PH8'],af:4}
  };
  // ST STM32_open_pin_data GPIO-STM32F427_gpio_v1_0_Modes.xml, BSD-3-Clause.
  // Copyright (c) 2021 STMicroelectronics; see thirdparty/stm32-pin-data.
  const f4Routes={"TIM2":{"af":1,"ch2":["PA1","PB3"],"ch1":["PA0","PA15","PA5"],"etr":["PA0","PA15","PA5"],"ch3":["PA2","PB10"],"ch4":["PA3","PB11"]},"TIM5":{"af":2,"ch2":["PA1","PH11"],"ch3":["PA2","PH12"],"ch4":["PA3","PI0"],"ch1":["PA0","PH10"]},"UART4":{"af":8,"rx":["PA1","PC11"],"tx":["PA0","PC10"]},"TIM1":{"af":1,"ch3":["PA10","PE13"],"ch4":["PA11","PE14"],"etr":["PA12","PE7"],"bkin":["PA6","PB12","PE15"],"ch1n":["PA7","PB13","PE8"],"ch1":["PA8","PE9"],"ch2":["PA9","PE11"],"ch2n":["PB0","PB14","PE10"],"ch3n":["PB1","PB15","PE12"]},"USART1":{"af":7,"rx":["PA10","PB7"],"tx":["PA9","PB6"],"cts":["PA11"],"rts":["PA12"]},"SPI1":{"af":5,"nss":["PA15","PA4"],"sck":["PA5","PB3"],"miso":["PA6","PB4"],"mosi":["PA7","PB5"]},"SPI3":{"af":6,"nss":["PA15","PA4"],"sck":["PB3","PC10"],"miso":["PB4","PC11"],"mosi":["PB5","PC12","PD6"],"afs":{"PD6":5}},"TIM9":{"af":3,"ch1":["PA2","PE5"],"ch2":["PA3","PE6"]},"USART2":{"af":7,"tx":["PA2","PD5"],"rx":["PA3","PD6"],"cts":["PA0","PD3"],"rts":["PA1","PD4"]},"TIM8":{"af":3,"ch1n":["PA5","PA7","PH13"],"bkin":["PA6","PI4"],"ch2n":["PB0","PB14","PH14"],"ch3n":["PB1","PB15","PH15"],"ch1":["PC6","PI5"],"ch2":["PC7","PI6"],"ch3":["PC8","PI7"],"ch4":["PC9","PI2"],"etr":["PA0","PI3"]},"TIM13":{"af":9,"ch1":["PA6","PF8"]},"TIM3":{"af":2,"ch1":["PA6","PB4","PC6"],"ch2":["PA7","PB5","PC7"],"ch3":["PB0","PC8"],"ch4":["PB1","PC9"],"etr":["PD2"]},"TIM14":{"af":9,"ch1":["PA7","PF9"]},"I2C3":{"af":4,"scl":["PA8","PH7"],"sda":["PC9","PH8"]},"I2C2":{"af":4,"scl":["PB10","PF1","PH4"],"sda":["PB11","PF0","PH5"]},"SPI2":{"af":5,"sck":["PB10","PB13","PD3","PI1"],"nss":["PB12","PB9","PI0"],"miso":["PB14","PC2","PI2"],"mosi":["PB15","PC3","PI3"]},"USART3":{"af":7,"tx":["PB10","PC10","PD8"],"rx":["PB11","PC11","PD9"],"cts":["PB13","PD11"],"rts":["PB14","PD12"]},"TIM12":{"af":9,"ch1":["PB14","PH6"],"ch2":["PB15","PH9"]},"I2C1":{"af":4,"scl":["PB6","PB8"],"sda":["PB7","PB9"]},"TIM4":{"af":2,"ch1":["PB6","PD12"],"ch2":["PB7","PD13"],"ch3":["PB8","PD14"],"ch4":["PB9","PD15"],"etr":["PE0"]},"TIM10":{"af":3,"ch1":["PB8","PF6"]},"TIM11":{"af":3,"ch1":["PB9","PF7"]},"UART5":{"af":8,"tx":["PC12"],"rx":["PD2"]},"USART6":{"af":8,"tx":["PC6","PG14"],"rx":["PC7","PG9"],"rts":["PG12","PG8"],"cts":["PG13","PG15"]},"UART8":{"af":8,"rx":["PE0"],"tx":["PE1"]},"SPI4":{"af":5,"nss":["PE11","PE4"],"sck":["PE12","PE2"],"miso":["PE13","PE5"],"mosi":["PE14","PE6"]},"UART7":{"af":8,"rx":["PE7","PF6"],"tx":["PE8","PF7"]},"SPI5":{"af":5,"mosi":["PF11","PF9"],"nss":["PF6","PH5"],"sck":["PF7","PH6"],"miso":["PF8","PH7"]},"SPI6":{"af":5,"miso":["PG12"],"sck":["PG13"],"mosi":["PG14"],"nss":["PG8"]}};
  Object.assign(f4Routes,{ETH:{"af":11,"refclk":["PA1"],"mdio":["PA2"],"mdc":["PC1"],"crsdv":["PA7"],"rxd0":["PC4"],"rxd1":["PC5"],"txen":["PB11","PG11"],"txd0":["PB12","PG13"],"txd1":["PB13","PG14"]},USB_OTG_FS:{dp:['PA12'],dm:['PA11'],vbus:['PA9'],id:['PA10'],af:10}});
  Object.assign(routes,{
    CAN1:{rx:['PA11','PB8','PD0'],tx:['PA12','PB9','PD1'],af:9},
    TIM1:{ch1:['PA8','PA8','PE9'],ch2:['PA9','PA9','PE11'],ch3:['PA10','PA10','PE13'],ch4:['PA11','PA11','PE14'],ch1n:['PB13','PA7','PE8'],ch2n:['PB14','PB0','PE10'],ch3n:['PB15','PB1','PE12'],bkin:['PB12','PA6','PE15'],etr:['PA12','PA12','PE7'],af:1},
    TIM2:{ch1:['PA0','PA15'],ch2:['PA1','PB3'],ch3:['PA2','PB10'],ch4:['PA3','PB11'],etr:['PA0','PA15'],af:1},
    TIM3:{ch1:['PA6','PB4','PC6'],ch2:['PA7','PB5','PC7'],ch3:['PB0','PB0','PC8'],ch4:['PB1','PB1','PC9'],etr:['PD2','PD2','PD2'],af:2},
    TIM4:{ch1:['PB6','PD12'],ch2:['PB7','PD13'],ch3:['PB8','PD14'],ch4:['PB9','PD15'],etr:['PE0','PE0'],af:2}
  });
  Object.assign(f4Routes,{"DCMI":{"af":13,"d1":["PA10","PC7","PH10"],"hsync":["PA4","PH8"],"pclk":["PA6"],"d0":["PA9","PC6","PH9"],"d10":["PB5","PD6","PI3"],"d5":["PB6","PD3","PI4"],"vsync":["PB7","PG9","PI5"],"d6":["PB8","PE5","PI6"],"d7":["PB9","PE6","PI7"],"d8":["PC10","PH6","PI1"],"d4":["PC11","PE4","PH14"],"d9":["PC12","PH7","PI2"],"d2":["PC8","PE0","PG10","PH11"],"d3":["PC9","PE1","PG11","PH12"],"d11":["PD2","PF10","PH15"],"d12":["PF11","PG6"],"d13":["PG15","PG7","PI0"]},"CAN1":{"af":9,"rx":["PA11","PB8","PD0","PI9"],"tx":["PA12","PB9","PD1","PH13"]},"CAN2":{"af":9,"rx":["PB12","PB5"],"tx":["PB13","PB6"]},"SAI1A":{"af":6,"sd":["PD6","PE6"],"mclk":["PE2"],"fs":["PE4"],"sck":["PE5"]},"SAI1B":{"af":6,"sd":["PE3","PF6"],"mclk":["PF7"],"sck":["PF8"],"fs":["PF9"]}});

  for(const [name,pins] of Object.entries({"USART2":["PA4","PD7"],"USART1":["PA8"],"USART3":["PB12","PC12","PD10"],"USART6":["PC8","PG7"]}))f4Routes[name].ck=pins;
  for(const table of [routes,f4Routes]){for(const route of Object.values(table)){for(const v of Object.values(route))if(typeof v==='object')Object.freeze(v);Object.freeze(route);}Object.freeze(table);}
  function registerDevice(id,profile) {
    if(!/^[a-z][a-z0-9_]*$/.test(id)||devices[id])throw new Error('Invalid or duplicate STM32 target: '+id);
    if(!['stm32f103-md','stm32f427'].includes(profile.family))throw new Error('STM32 register layout is not implemented');
    const f4=profile.family==='stm32f427';
    if(!(f4?[1048576,2097152]:[65536,131072]).includes(profile.flash)
      ||profile.sram!==(f4?196608:20480)||profile.ccm!==(f4?65536:0))throw new Error('Invalid STM32 memory profile');
    devices[id]=Object.freeze({...profile,core:f4?'cortex-m4':'cortex-m3',hsiHz:f4?16000000:8000000,
      maximumHz:f4?180000000:72000000,ports:f4?'ABCDEFGHI':'ABCD',rcc:f4?0x40023800:0x40021000,
      gpio:f4?0x40020000:0x40010800,gpioStride:f4?0x400:0x400,flashControl:f4?0x40023c00:0x40022000,
      exti:f4?0x40013c00:0x40010400,syscfg:f4?0x40013800:0x40010000,interrupts:f4?91:43,routes:f4?f4Routes:routes});
  }
  for(const id of ['stm32f103c8','stm32f103cb','stm32f103r8','stm32f103rb'])
    registerDevice(id,{family:'stm32f103-md',flash:id.endsWith('8')?65536:131072,sram:20480,ccm:0});
  for(const id of ['stm32f427vg','stm32f427vi','stm32f427zg','stm32f427zi'])
    registerDevice(id,{family:'stm32f427',flash:id.endsWith('i')?2097152:1048576,sram:196608,ccm:65536});
  // Peripherals publish their next deadline on assignment, including reset.
  // Keep inactive units out of event scans without changing their MMIO state.
  function deadlines(units){
    if(units.length>31)throw new Error('Too many scheduled STM32 units');
    let mask=0,minimum=Infinity,dirty=false;
    units.forEach((unit,index)=>{
      let value=unit.next;const bit=1<<index;
      if(value<Infinity){mask|=bit;minimum=Math.min(minimum,value);}
      Object.defineProperty(unit,'next',{enumerable:true,get:()=>value,set(next){
        if(next===value)return;
        if(value===minimum)dirty=true;
        value=next;if(next<Infinity)mask|=bit;else mask&=~bit;
        if(next<minimum)minimum=next;
      }});
    });
    return {next(){if(dirty){minimum=Infinity;for(let bits=mask;bits;bits&=bits-1){
          const next=units[31-Math.clz32(bits&-bits)].next;if(next<minimum)minimum=next;
        }dirty=false;}return minimum;},
      advance(time){
        // Preserve unit order and observe newly scheduled later peers, just
        // like the reference scan, including synchronous DMA/trigger callbacks.
        for(let index=0;index<units.length;++index)if(mask&(1<<index)){
          const unit=units[index];if(unit.next<=time+1e-15)unit.advance(time);
        }
      }};
  }
  global.CircuitAliveSTM32={registerDevice,deadlines,device(id,descriptor){
      if(devices[id])return devices[id];
      // A new package/part can supply a verified existing-family profile in its
      // .casim. This cannot turn an unknown register architecture into an F1/F4.
      if(descriptor){registerDevice(id,descriptor);return devices[id];}
      throw new Error('Unsupported exact STM32 target: '+id);},
    capabilities:Object.freeze({status:'experimental',cpu:'functional ARMv7-M Thumb/Thumb-2; F427 FP32/FP16/fixed-point and DSP subset',
      peripherals:Object.freeze(['RCC','GPIO','AFIO/SYSCFG alternate functions','EXTI interrupts/events','NVIC priority grouping','SysTick',
        'TIM1..4 (F103) / TIM1..14 (F427): PWM, capture, compare, triggers and DMA',
        'USART asynchronous/synchronous clock, LIN break, half-duplex and RTS/CTS',
        'SPI 8/16-bit controller/target, CRC, bidirectional and receive-only','I2C 7/10-bit controller/target',
        'bxCAN: filters, mailboxes, FIFOs, loopback and electrical peers',
        'F427 SDIO with explicit virtual SD media; FMC explicit SRAM/SDRAM attachments',
        'F427 DMA2D fill/copy/PFC/blend/CLUT; DCMI pixel capture; SAI and I2S serial audio',
        'F427 MPU regions, permissions and execute-never; MemManage/UsageFault status',
        'STOP/STANDBY/SLEEPONEXIT, EXTI/WKUP wake; SRAM boot and explicit system ROM image',
        'USB FS device: firmware endpoints, control/bulk/interrupt and SOF','F427 Ethernet RMII MAC/DMA',
        'ADC regular/injected/multimode conversion','DMA channels/streams','DAC and backup SRAM (F427)',
        'Flash program/erase and option bytes/WRP/RDP','CRC','RTC','IWDG/WWDG',
        'Host Bridge GDB: core/FPU registers, memory, PC breakpoints, steps and Flash download']),
      unsupported:Object.freeze(['USB host/OTG/HS/isochronous/DMA and F103 double buffers',
        'Ethernet PTP/wake-on-LAN/MII/jumbo frames','CAN full error-frame/bus-off recovery conformance',
        'FMC NAND/NOR/PC-card, physical SDIO card wiring and detailed external-memory bus timing',
        'SAI MCLK/synchronous/SPDIF/AC97, I2S MCLK/PCM/full-duplex extensions and complete embedded-sync/JPEG DCMI',
        'SWD/JTAG/watchpoints/trace and complete ARM/DSP instruction/fault conformance',
        'Flash PCROP/OTP/dual-bank boot/DB1M and complete read-protection behavior',
        'ADC alternate injected multimode and all multimode DMA packing',
        'USART IrDA/smartcard','SPI TI','I2C SMBus/PEC']),
      timing:'Instruction costs, ideal clock startup, low-power transitions and bus transfers are functional approximations; not cycle accurate'})};
})(globalThis);
