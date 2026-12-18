/* STM32 functional SoC and sampled electrical adapter.
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Load cortex-m.js and stm32-devices.js first. All time is simulated time.
 */
(function(global) {
  'use strict';
  global.createDevice=function(config) {
    const profile=global.CircuitAliveSTM32.device(config.device),f4=profile.family==='stm32f427';
    // The typed-array constructor copies an array directly. Uint8Array.from
    // materializes an iterator temporary in QuickJS and exceeds the per-device
    // memory budget with a full 2 MiB F427 image.
    const options=config.options||{},pins=new Set(config.pins),original=new Uint8Array(config.firmware);
    if(original.length>profile.flash)throw new Error('Firmware exceeds '+config.device+' Flash capacity');
    const supplyMin=options.supplyMin??2, supplyMax=options.supplyMax??3.6;
    if(!(config.clockHz>0)||!(supplyMin>0)||supplyMax<supplyMin)throw new Error('Invalid STM32 clock or supply range');
    let flash,ram,ccm,backupRam,backupPowered=false,cpu,now=0,confirmed=0,active=false,voltages=Object.create(null),events=[],queued=[],states=Object.create(null),analogLevels=new Map(),levels=Object.create(null);
    let rcc,gpio,syscfg,exti,system,enabled,pending,priorities,activeExceptions,systick,frequency,serial,alternate,analogDMA,timerBridge,systemRuntime,resetRequested=0;
    const gpioPins=Array.from(pins).filter(p=>/^P[A-I](?:[0-9]|1[0-5])$/.test(p));
    for(const pin of pins)if(!['VCC','GND','RESET','BOOT0','VDDA','VREF','VBAT'].includes(pin)
      &&(!gpioPins.includes(pin)||!profile.ports.includes(pin[1])))throw new Error('Unsupported '+config.device+' pin: '+pin);
    const readVoltage=p=>(voltages[p]??0)-(voltages.GND??0);
    const high=p=>readVoltage(p)>readVoltage('VCC')*.5;
    const emit=(pin,drive,time=now)=>{const level=drive===5?analogLevels.get(pin)??0:0;if(pins.has(pin)&&(states[pin]!==drive||levels[pin]!==level)){states[pin]=drive;levels[pin]=level;events.push({pin,drive,time,...(drive===5?{level}:{})});}};
    const unsupported=(kind,address)=>{throw new Error('Unsupported STM32 '+kind+' at 0x'+address.toString(16)+' (PC 0x'+(cpu?cpu.r[15].toString(16):'reset')+')');};
    function memory(address,size) {
      if(address<flash.length&&size<=flash.length-address)return [flash,address,false]; // boot alias
      if(address>=0x08000000&&address-0x08000000<=flash.length-size)return [flash,address-0x08000000,false];
      if(address>=0x20000000&&address-0x20000000<=ram.length-size)return [ram,address-0x20000000,true];
      if(ccm.length&&address>=0x10000000&&address-0x10000000<=ccm.length-size)return [ccm,address-0x10000000,true];
      if(f4&&address>=0x40024000&&address-0x40024000<=4096-size){
        if(!peripheralEnabled('ahb',18))unsupported('clock-gated backup SRAM',address);return [backupRam,address-0x40024000,true];}
      return null;
    }
    function read(address,size) {
      address>>>=0;const region=memory(address,size);
      if(region){let v=0;for(let i=0;i<size;i++)v|=region[0][region[1]+i]<<(8*i);return v>>>0;}
      if(address>=0x22000000&&address<0x24000000&&size===4){const offset=address-0x22000000;return (read(0x20000000+(offset>>>5),1)>>>((offset>>>2)&7))&1;}
      if(address>=0x42000000&&address<0x44000000&&size===4){const offset=address-0x42000000;return (read(0x40000000+(offset>>>5),1)>>>((offset>>>2)&7))&1;}
      if((address&3)+size>4)unsupported('unaligned peripheral read',address);
      return ((readRegister((address&~3)>>>0)>>>((address&3)*8))& (size===4?0xffffffff:2**(size*8)-1))>>>0;
    }
    function write(address,value,size) {
      address>>>=0;value>>>=0;const region=memory(address,size);
      if(region){if(!region[2]){systemRuntime.program(0x08000000+region[1],value,size);return;}for(let i=0;i<size;i++)region[0][region[1]+i]=(value>>>(i*8))&255;cpu.exclusive=null;return;}
      if((address>=0x22000000&&address<0x24000000||address>=0x42000000&&address<0x44000000)&&size===4){
        const peripheral=address>=0x42000000,offset=address-(peripheral?0x42000000:0x22000000),byte=(peripheral?0x40000000:0x20000000)+(offset>>>5),bit=1<<((offset>>>2)&7);
        write(byte,(read(byte,1)&~bit)|((value&1)?bit:0),1);return;
      }
      if((address&3)+size>4)unsupported('unaligned peripheral write',address);
      const mask=size===4?0xffffffff:(2**(size*8)-1)<<((address&3)*8);
      writeRegister((address&~3)>>>0,(value<<((address&3)*8))>>>0,mask>>>0);
    }
    function clocks() {
      const cfgr=rcc[f4?8:4]||0,source=cfgr&3,hsi=profile.hsiHz,hse=config.clockHz;
      let clock=hsi;
      if(source===1)clock=hse;
      else if(source===2){if(f4){const pll=rcc[4],m=pll&63,n=(pll>>>6)&511,p=(((pll>>>16)&3)+1)*2;
          if(!m||n<50)throw new Error('Invalid STM32F4 PLL configuration');clock=((pll&0x400000)?hse:hsi)/m*n/p;}
        else clock=((cfgr&0x10000)?hse/((cfgr&0x20000)?2:1):hsi/2)*Math.min(16,((cfgr>>>18)&15)+2);}
      const hp=(cfgr>>>4)&15;clock/=[1,1,1,1,1,1,1,1,2,4,8,16,64,128,256,512][hp];
      if(!(clock>0)||clock>profile.maximumHz+.5)throw new Error('STM32 system clock exceeds device rating: '+clock+' Hz');
      frequency=clock;
    }
    function busFrequency(bus){if(bus==='ahb')return frequency;const bits=(rcc[f4?8:4]>>>(bus==='apb2'?(f4?13:11):(f4?10:8)))&7;return frequency/(bits<4?1:1<<(bits-3));}
    function peripheralEnabled(bus,bit){return !!(rcc[bus==='ahb'?(f4?0x30:0x14):bus==='apb2'?(f4?0x44:0x18):(f4?0x40:0x1c)]&(1<<bit));}
    function routePins(name,role){const route=profile.routes[name];if(!route||!Array.isArray(route[role]))return [];let candidates=route[role];
      if(!f4){const map=syscfg[4]??0;let selection=0;
        if(name==='SPI1')selection=map&1;else if(name==='I2C1')selection=(map>>1)&1;
        else if(name==='USART1')selection=(map>>2)&1;else if(name==='USART2')selection=(map>>3)&1;
        else if(name==='USART3')selection=((map>>4)&3)===3?2:((map>>4)&3)===1?1:0;
        else if(name==='TIM1')selection=((map>>6)&3)===3?2:((map>>6)&3)===1?1:0;
        else if(name==='TIM2'){const remap=(map>>8)&3;selection=['ch1','ch2','etr'].includes(role)?(remap&1):((remap>>1)&1);}
        else if(name==='TIM3')selection=((map>>10)&3)===3?2:((map>>10)&3)===2?1:0;
        else if(name==='TIM4')selection=(map>>12)&1;
        candidates=[candidates[selection]];
      }
      return candidates.filter(pin=>{if(!pin||!pins.has(pin))return false;const index=profile.ports.indexOf(pin[1]),bit=+pin.slice(2);if(index<0||!portEnabled(index))return false;
        const g=gpio[index];if(f4)return ((g[0]>>>(bit*2))&3)===2&&((g[bit<8?0x20:0x24]>>>((bit&7)*4))&15)===(route.afs?.[pin]??route.af);
        const cfg=(g[bit<8?0:4]>>>((bit&7)*4))&15;return (cfg&3)?(cfg>>2)>=2:true;
      });
    }
    function alternateDrive(pin){for(const [key,value] of alternate){const split=key.lastIndexOf(':');if(routePins(key.slice(0,split),key.slice(split+1)).includes(pin))return value;}return null;}
    function knownAlternate(pin){for(const [name,route] of Object.entries(profile.routes))for(const role of Object.keys(route))if(role!=='af'&&routePins(name,role).includes(pin))return true;return false;}
    const peripheralEnv={f4,profile,pins,options,hseHz:config.clockHz,now:()=>now,frequency:busFrequency,enabled:peripheralEnabled,irq,
      read:(name,role)=>{const mapped=routePins(name,role);return mapped.length?high(mapped[0]):false;},
      drive:(name,role,value,time)=>{alternate.set(name+':'+role,value);for(const pin of routePins(name,role))emit(pin,portDrive(profile.ports.indexOf(pin[1]),+pin.slice(2)),time);},
      dma:(name,direction)=>{if(analogDMA)analogDMA.request(name,direction);},voltage:readVoltage,readMemory:read,writeMemory:write,
      referenceVoltage:()=>Object.hasOwn(voltages,'VREF')?readVoltage('VREF'):Object.hasOwn(voltages,'VDDA')?readVoltage('VDDA'):readVoltage('VCC'),
      adcFrequency:common=>busFrequency('apb2')/[2,4,6,8][f4?(common>>>16)&3:(rcc[4]>>>14)&3],
      trigger:(name,time)=>{if(analogDMA)analogDMA.trigger(name,time);},
      dac:(pin,level,time)=>{if(level===undefined)analogLevels.delete(pin);else analogLevels.set(pin,level);if(pins.has(pin))emit(pin,portDrive(profile.ports.indexOf(pin[1]),+pin.slice(2)),time);},
      flashData:()=>flash,powered:()=>readVoltage('VCC')>=supplyMin&&readVoltage('VCC')<=supplyMax,
      reset:reason=>{resetRequested|=reason;},rcc:kind=>rcc[kind==='backup'?(f4?0x70:0x20):(f4?8:4)]??0,
      backupWritable:()=>!!(system[0x40007000]&0x100),
      exti:line=>{exti[0x14]=(exti[0x14]??0)|(1<<line);if(exti[0]&(1<<line))irq(line===17?57:line===22?19:16+(line<5?6+line:line<10?23:40));},
      peripheralAddress:(name,direction)=>{const unit=serial.units.find(u=>u.name===name);return unit?unit.base+(name.startsWith('SPI')?12:name.startsWith('I2C')?16:4):undefined;}};
    function portEnabled(index) {return !!(rcc[f4?0x30:0x18]&(1<<(f4?index:index+2)));}
    function portDrive(index,bit) {
      if(!active||!portEnabled(index))return 0;
      const g=gpio[index],mask=1<<bit;
      const pin='P'+profile.ports[index]+bit,peripheral=alternateDrive(pin);
      if(f4){const mode=(g[0]>>>(bit*2))&3,pull=(g[0xc]>>>(bit*2))&3;
        if(mode===1)return g[0x14]&mask?(g[4]&mask?0:2):1;
        if(mode===2){const af=(g[bit<8?0x20:0x24]>>>((bit&7)*4))&15;
          const debug=af===0&&(index===0&&bit>=13||index===1&&(bit===3||bit===4));
          if(peripheral!==null){const drive=(g[4]&mask)&&peripheral===2?0:peripheral;return drive|| (pull===1?3:pull===2?4:0);}
          if(!debug&&!knownAlternate(pin))unsupported('alternate GPIO function',profile.gpio+index*profile.gpioStride);return pull===1?3:pull===2?4:0;}
        return mode===3?(analogLevels.has(pin)?5:0):pull===1?3:pull===2?4:0;
      }
      const cfg=(g[bit<8?0:4]>>>((bit&7)*4))&15,mode=cfg&3,cnf=cfg>>2,output=!!(g[0xc]&mask);
      if(mode){if(cnf>=2){if(peripheral!==null)return cnf===3&&peripheral===2?0:peripheral;
          if(!knownAlternate(pin))unsupported('alternate GPIO function',profile.gpio+index*profile.gpioStride);return 0;}return output?(cnf===1?0:2):1;}
      return cnf===2?(output?3:4):0;
    }
    function publishGPIO(index) {const letter=profile.ports[index];for(let bit=0;bit<16;bit++)if(pins.has('P'+letter+bit))emit('P'+letter+bit,portDrive(index,bit));}
    function irq(number) {pending.add(number);if(cpu)cpu.event=true;}
    function priority(number) {return number===2?-2:number===3?-1:priorities[number]??0;}
    function preemptionPriority(value){if(value<0||value===256)return value;const bits=Math.min(4,7-((system[0xd0c]>>8)&7));return value>>>(8-bits);}
    function peripheralInterrupts(){for(const unit of serial.units)unit.flags();for(const adc of analogDMA.adcs)adc.flags();for(const timer of timerBridge.units)timer.flags();systemRuntime.interrupts();}
    function serviceInterrupt() {
      const current=cpu.ipsr?preemptionPriority(priority(cpu.ipsr)):256;let selected=0,best=256;
      for(const number of pending){if(number>=16&&!enabled.has(number))continue;
        cpu.sleeping=false;
        const p=priority(number),preemption=preemptionPriority(p);if(cpu.faultmask&&number!==2||cpu.primask&&number>=4||cpu.basepri&&preemption>=preemptionPriority(cpu.basepri)&&number>=4)continue;
        if(preemption<current&&(p<best||p===best&&(!selected||number<selected))){selected=number;best=p;}}
      if(selected){pending.delete(selected);activeExceptions.add(selected);cpu.exception(selected,system[0xd08]);return 12;}return 0;
    }
    function sampleEXTI(previous) {
      for(let bit=0;bit<16;bit++){
        const select=(syscfg[(f4?8:8)+((bit>>2)*4)]>>>((bit&3)*4))&15;
        if(select>=profile.ports.length)continue;const pin='P'+profile.ports[select]+bit;
        if(!pins.has(pin))continue;const before=previous[pin],after=high(pin);
        if(before===undefined||before===after)continue;
        if((after?exti[8]:exti[12])&(1<<bit)){exti[0x14]|=1<<bit;peripheralEnv.trigger('EXTI'+bit,confirmed);if(exti[0]&(1<<bit))irq(16+(bit<5?6+bit:bit<10?23:40));}
      }
    }
    function sync(time) {
      let delta=time-now;if(delta<0)delta=0;
      if(systick.control&1){const ticks=delta*frequency/((systick.control&4)?1:8)+systick.fraction;
        const whole=Math.floor(ticks+1e-8);systick.fraction=ticks-whole;
        if(whole){const remaining=systick.value||systick.load+1;
          if(whole>=remaining){systick.countflag=true;if(systick.control&2)irq(15);
            const period=systick.load+1,phase=(whole-remaining)%period;systick.value=phase?period-phase:0;}
          else systick.value=remaining-whole;}}
      now=time;
      if(timerBridge)timerBridge.advance(time);
      if(serial)serial.advance(time);
      if(analogDMA)analogDMA.advance(time);
      if(systemRuntime)systemRuntime.advance(time);
    }
    function nextPeripheral() {
      let next=Infinity;
      if(serial)next=serial.next();
      if(analogDMA)next=Math.min(next,analogDMA.next());
      if(systick.control&1)next=Math.min(next,now+((systick.value||systick.load+1)-systick.fraction)*((systick.control&4)?1:8)/frequency);
      if(timerBridge)next=Math.min(next,timerBridge.next());
      if(systemRuntime)next=Math.min(next,systemRuntime.next());
      return next;
    }
    const merge=(old,value,mask)=>((old&~mask)|(value&mask))>>>0;
    function readRegister(address) {
      if(serial){const result=serial.read(address);if(result)return result.value;}
      if(analogDMA){const result=analogDMA.read(address);if(result)return result.value;}
      if(timerBridge){const result=timerBridge.read(address);if(result)return result.value;}
      if(systemRuntime){const result=systemRuntime.read(address);if(result)return result.value;}
      if(address>=profile.rcc&&address<profile.rcc+(f4?0x98:0x30))return rcc[address-profile.rcc]??0;
      for(let index=0;index<gpio.length;index++)if(address>=profile.gpio+index*profile.gpioStride&&address<profile.gpio+index*profile.gpioStride+(f4?0x2c:0x1c)){
        const offset=address-profile.gpio-index*profile.gpioStride;if(!portEnabled(index))return 0;
        if(offset===(f4?0x10:8)){let v=0;for(let bit=0;bit<16;bit++)if(high('P'+profile.ports[index]+bit))v|=1<<bit;return v;}
        if(offset===(f4?0x1c:0x18)){const g=gpio[index];if(g.lockStage===3){g.locked=g.lockMask;g.lockStage=4;return g.locked;}
          return g.lockStage===4?g.locked|0x10000:g[offset]??0;}
        return gpio[index][offset]??0;
      }
      if(address>=profile.syscfg&&address<profile.syscfg+0x20)return syscfg[address-profile.syscfg]??0;
      if(address>=profile.exti&&address<=profile.exti+0x14)return exti[address-profile.exti]??0;
      if(address===profile.flashControl)return system.flashACR;
      if(address===0x40007000||address===0x40007004)return system[address]??0;
      if(address===0xe000e010){const v=systick.control|(systick.countflag?65536:0);systick.countflag=false;return v;}
      if(address===0xe000e014)return systick.load;if(address===0xe000e018)return systick.value;
      if(address===0xe000e01c)return 0; // no external reference calibration
      if(address===0xe000ed00)return f4?0x410fc241:0x411fc231;
      if(address===0xe000e004)return Math.ceil(profile.interrupts/32)-1;
      if(address===0xe000ed04){let v=cpu.ipsr;if(pending.has(15))v|=1<<26;if(pending.has(14))v|=1<<28;return v>>>0;}
      if(address===0xe000ed0c)return 0xfa050000|(system[0xd0c]&0x700);
      if(address>=0xe000ed08&&address<=0xe000ed24)return system[address-0xe000e000]??0;
      if(address===0xe000ed88)return system[0xd88]??0;
      if(f4&&address===0xe000ef34)return cpu.fpccr;
      if(f4&&address===0xe000ef38)return 0;
      if(f4&&address===0xe000ef3c)return cpu.fpdscr;
      if(f4&&address===0xe000ef40)return 0x10110021;
      if(f4&&address===0xe000ef44)return 0x11000011;
      if(address>=0xe000e400&&address<0xe000e460){let v=0;for(let i=0;i<4;i++)v|=(priorities[16+address-0xe000e400+i]??0)<<(8*i);return v>>>0;}
      for(const [base,set] of [[0xe000e100,enabled],[0xe000e180,enabled],[0xe000e200,pending],[0xe000e280,pending],[0xe000e300,activeExceptions]])
        if(address>=base&&address<base+12){let value=0;for(let i=0;i<32;i++)if(set.has(16+(address-base)*8+i))value|=1<<i;return value>>>0;}
      // Factory identification values used by CMSIS/HAL; no unique random identity.
      if(address===0xe0042000)return f4?0x10036419:0x20036410;
      if(address===(f4?0x1fff7a20:0x1ffff7e0))return (profile.flash/1024)<<(f4?16:0);
      if(address>=(f4?0x1fff7a10:0x1ffff7e8)&&address<(f4?0x1fff7a1c:0x1ffff7f4))return 0;
      unsupported('register read',address);
    }
    function writeRegister(address,value,mask) {
      if(serial&&serial.write(address,value,mask))return;
      if(analogDMA&&analogDMA.write(address,value,mask)){serial.refresh();return;}
      if(timerBridge&&timerBridge.write(address,value,mask))return;
      if(systemRuntime&&systemRuntime.write(address,value,mask))return;
      if(address>=profile.rcc&&address<profile.rcc+(f4?0x98:0x30)){
        const offset=address-profile.rcc,v=merge(rcc[offset]??0,value,mask);
        if(offset===0){rcc[0]=(v&~0x02020002)|((v&1)?2:0)|((v&0x10000)?0x20000:0)|((v&0x1000000)?0x2000000:0);}
        else if(offset===(f4?8:4)){rcc[offset]=(v&~12)|((v&3)<<2);clocks();}
        else if(offset===(f4?0x70:0x20)){rcc[offset]=(v&~2)|((v&1)?2:0);if((v&0x10000)&&systemRuntime)systemRuntime.resetBackup();}
        else if(offset===(f4?0x74:0x24))rcc[offset]=(v&~0xfd000002)|((v&1)?2:0)|((v&0x1000000)?0:((rcc[offset]??0)&0xfc000000));
        else rcc[offset]=v;
        if(offset===(f4?0x30:0x18))for(let i=0;i<gpio.length;i++)publishGPIO(i);
        const resetOffset=f4?0x10:0x0c;if(offset===resetOffset)for(let i=0;i<gpio.length;i++)if(v&(1<<(f4?i:i+2))){resetPort(i);publishGPIO(i);}
        if(serial){serial.refresh();if(offset===(f4?0x20:0x10))serial.reset('apb1',v);if(offset===(f4?0x24:0xc))serial.reset('apb2',v);}
        if(timerBridge){timerBridge.refresh();if(offset===(f4?0x20:0x10))timerBridge.reset('apb1',v);if(offset===(f4?0x24:0xc))timerBridge.reset('apb2',v);}
        if(analogDMA){if(offset===(f4?0x20:0x10))analogDMA.reset('apb1',v);if(offset===(f4?0x24:0xc))analogDMA.reset('apb2',v);if(f4&&offset===0x10)analogDMA.reset('ahb',v);}
        return;
      }
      for(let index=0;index<gpio.length;index++)if(address>=profile.gpio+index*profile.gpioStride&&address<profile.gpio+index*profile.gpioStride+(f4?0x2c:0x1c)){
        if(!portEnabled(index))return;const offset=address-profile.gpio-index*profile.gpioStride,g=gpio[index],v=value&mask,odr=f4?0x14:0xc;
        if(offset===(f4?0x18:0x10))g[odr]=((g[odr]&~(v>>>16))|(v&65535))&65535;
        else if(!f4&&offset===0x14)g[odr]&=~v;
        else if(offset===(f4?0x10:8))return;
        else if(offset===(f4?0x1c:0x18)){
          if(g.lockStage===4)return;const key=!!(v&0x10000),bits=v&65535;
          if(!g.lockStage&&key){g.lockMask=bits;g.lockStage=1;}
          else if(g.lockStage===1&&!key&&bits===g.lockMask)g.lockStage=2;
          else if(g.lockStage===2&&key&&bits===g.lockMask)g.lockStage=3;
          else g.lockStage=0;g[offset]=bits;
        }
        else{
          let writable=mask;
          for(let bit=0;bit<16;bit++)if(g.locked&(1<<bit)){
            if(f4){if([0,8,12].includes(offset))writable&=~(3<<(bit*2));else if(offset===4)writable&=~(1<<bit);
              else if(offset===(bit<8?32:36))writable&=~(15<<((bit&7)*4));}
            else if(offset===(bit<8?0:4))writable&=~(15<<((bit&7)*4));
          }
          g[offset]=merge(g[offset]??0,value,writable);
        }
        publishGPIO(index);return;
      }
      if(address>=profile.syscfg&&address<profile.syscfg+0x20){const off=address-profile.syscfg;
        if(!f4&&off===0&&value)unsupported('AFIO event output',address);syscfg[off]=merge(syscfg[off]??0,value,mask);return;}
      if(address>=profile.exti&&address<=profile.exti+0x14){const off=address-profile.exti,v=value&mask;
        if(off===0x14)exti[off]&=~v;else if(off===0x10){exti[0x14]|=v;for(let bit=0;bit<16;bit++)if(v&exti[0]&(1<<bit))irq(16+(bit<5?6+bit:bit<10?23:40));}
        else{if(off===4&&v)unsupported('EXTI event mode',address);exti[off]=merge(exti[off]??0,value,mask);}return;}
      if(address===profile.flashControl){system.flashACR=merge(system.flashACR,value,mask);return;}
      if(address===0x40007000||address===0x40007004){system[address]=merge(system[address]??0,value,mask);
        // Ideal regulator ready/overdrive ready for the Cube clock startup path.
        if(f4){system[0x40007004]=((system[0x40007000]&0x4000)?0x4000:0)|((system[0x40007000]&0x10000)?0x10000:0)|((system[0x40007000]&0x20000)?0x20000:0);}return;}
      if(address===0xe000e010){systick.control=merge(systick.control,value,mask)&7;return;}
      if(address===0xe000e014){systick.load=merge(systick.load,value,mask)&0xffffff;return;}
      if(address===0xe000e018){systick.value=0;systick.fraction=0;systick.countflag=false;return;}
      if(address===0xe000ed04){if(value&(1<<25))pending.delete(15);if(value&(1<<26))irq(15);if(value&(1<<27))pending.delete(14);if(value&(1<<28))irq(14);return;}
      if(address===0xe000ed0c){if((value>>>16)!==0x5fa)return;if(value&4){resetRequested|=0x10000000;return;}system[0xd0c]=value&0x700;return;}
      if(address===0xe000ed08){system[0xd08]=value&0xffffff80;return;}
      if(f4&&address===0xe000ef34){cpu.fpccr=merge(cpu.fpccr,value,mask)&0xc0000000;return;}
      if(f4&&address===0xe000ef3c){cpu.fpdscr=merge(cpu.fpdscr,value,mask)&0x07c00000;return;}
      if(address>=0xe000ed18&&address<=0xe000ed20){for(let i=0;i<4;i++)if(mask&(255<<(i*8)))priorities[4+address-0xe000ed18+i]=(value>>>(i*8))&0xf0;system[address-0xe000e000]=merge(system[address-0xe000e000]??0,value,mask);return;}
      if(address===0xe000ed10||address===0xe000ed14||address===0xe000ed24||address===0xe000ed88){
        if(address===0xe000ed10&&(value&6))unsupported('deep sleep/SLEEPONEXIT',address);
        system[address-0xe000e000]=merge(system[address-0xe000e000]??0,value,mask);return;}
      if(address>=0xe000e400&&address<0xe000e460){for(let i=0;i<4;i++)if(mask&(255<<(i*8)))priorities[16+address-0xe000e400+i]=(value>>>(i*8))&0xf0;return;}
      for(const [base,set,clear] of [[0xe000e100,enabled,false],[0xe000e180,enabled,true],[0xe000e200,pending,false],[0xe000e280,pending,true]])
        if(address>=base&&address<base+12){for(let i=0;i<32;i++)if(value&mask&(1<<i)){const number=16+(address-base)*8+i;if(number>=16+profile.interrupts)continue;if(clear)set.delete(number);else set.add(number);}return;}
      if(address===0xe000ef00){if((value&511)<profile.interrupts)irq(16+(value&511));return;}
      unsupported('register write',address);
    }
    function resetPort(index) {
      const g=gpio[index]=Object.create(null);
      g.locked=0;g.lockStage=0;g.lockMask=0;
      if(f4){g[0]=index===0?0xa8000000:index===1?0x280:0;g[4]=0;g[8]=index===0?0x0c000000:index===1?0xc0:0;g[12]=index===0?0x64000000:index===1?0x100:0;g[0x14]=0;}
      else{g[0]=0x44444444;g[4]=0x44444444;g[12]=0;}
    }
    function restart(session,reason=0x04000000) {
      const resetFlags=session?0x0c000000:((rcc?.[f4?0x74:0x24]??0)&0xfc000000)|reason;
      const retained=!session&&systemRuntime?systemRuntime.retain():null;resetRequested=0;
      const backupRcc=session?0:rcc?.[f4?0x70:0x20]??0;
      if(session){flash=new Uint8Array(profile.flash);flash.fill(255);flash.set(original);ram=new Uint8Array(profile.sram);ccm=new Uint8Array(profile.ccm);backupRam=new Uint8Array(f4?4096:0);backupPowered=false;}
      rcc=Object.create(null);rcc[0]=0x83;rcc[f4?8:4]=0;if(f4){rcc[4]=0x24003010;rcc[0x30]=0x100000;rcc[0x40]=0;rcc[0x44]=0;}else{rcc[0x14]=0x14;rcc[0x18]=0;rcc[0x1c]=0;}
      rcc[f4?0x74:0x24]=resetFlags;
      rcc[f4?0x70:0x20]=backupRcc;
      gpio=[];for(let i=0;i<profile.ports.length;i++)resetPort(i);
      syscfg=Object.create(null);exti=Object.create(null);system={0xd08:0x08000000,0xd0c:0,0xd14:0x200,flashACR:0};
      enabled=new Set();pending=new Set();activeExceptions=new Set();priorities=Object.create(null);
      systick={control:0,load:0,value:0,fraction:0,countflag:false};
      frequency=profile.hsiHz;
      alternate=new Map();analogLevels=new Map();serial=global.createSTM32Serial(peripheralEnv);analogDMA=global.createSTM32AnalogDMA(peripheralEnv);timerBridge=global.createSTM32Timers(peripheralEnv);
      systemRuntime=global.createSTM32System(peripheralEnv,retained);
      cpu=new global.CircuitAliveCortexM.CortexM({read,write,fpu:f4,dsp:f4,fpuAllowed:()=>((system[0xd88]??0)&0xf00000)===0xf00000,
        validSP:sp=>(sp>=0x20000000&&sp<=0x20000000+ram.length)||(ccm.length&&sp>=0x10000000&&sp<=0x10000000+ccm.length),
        svc:()=>{activeExceptions.add(11);cpu.exception(11,system[0xd08]);},returned:number=>{activeExceptions.delete(number);peripheralInterrupts();}});
      for(const pin of gpioPins)emit(pin,0);
    }
    function reset() {now=confirmed=0;events=[];queued=[];states=Object.create(null);levels=Object.create(null);voltages=Object.create(null);active=false;restart(true);events=[];}
    function advanceTo(deadline,inputs) {
      if(!Number.isFinite(deadline)||deadline<confirmed)throw new Error('Invalid STM32 deadline');
      events=[];const previous=Object.create(null);for(const pin of gpioPins)previous[pin]=high(pin);
      for(const input of inputs)voltages[input.pin]=input.voltage;
      const supply=readVoltage('VCC'),powered=supply>=supplyMin&&supply<=supplyMax;
      const backupPower=powered||readVoltage('VBAT')>1.5;
      if(backupPowered&&!backupPower){backupRam.fill(0);systemRuntime.resetBackup();rcc[f4?0x70:0x20]=0;}
      backupPowered=backupPower;
      const resetHigh=!pins.has('RESET')||!Object.hasOwn(voltages,'RESET')||high('RESET');
      if(pins.has('BOOT0')&&high('BOOT0'))throw new Error('STM32 system-memory/SRAM boot is not implemented; connect BOOT0 LOW');
      const run=powered&&resetHigh;
      if(run!==active){active=run;const saved=now;now=confirmed;if(run)restart(false);else for(const p of gpioPins)emit(p,0);now=Math.max(saved,confirmed);}
      if(!run){now=deadline;systemRuntime.advance(deadline);queued=[];confirmed=deadline;return events;}
      sampleEXTI(previous);
      serial.sample(confirmed);
      timerBridge.sample(confirmed);
      analogDMA.sample(confirmed);
      // An instruction is atomic. Outputs after this deadline stay private until
      // the following window; GPIO reads use this window's held electrical inputs.
      while(now<deadline-1e-15){
        if(resetRequested){restart(false,resetRequested);continue;}
        if(systemRuntime.stalls(cpu.r[15])){sync(Math.min(deadline,systemRuntime.busyUntil(),nextPeripheral()));continue;}
        let cycles=serviceInterrupt();
        if(!cycles){if(cpu.sleeping){const next=Math.min(deadline,nextPeripheral());sync(next);if(next>=deadline-1e-15)break;continue;}cycles=cpu.step();}
        sync(now+cycles/frequency);
      }
      const all=queued.concat(events);all.sort((a,b)=>a.time-b.time);queued=all.filter(e=>e.time>deadline+1e-15);
      confirmed=deadline;return all.filter(e=>e.time<=deadline+1e-15);
    }
    reset();
    return {reset,advanceTo,nextEventTime:()=>confirmed+(config.quantumSeconds||1e-6)};
  };
})(globalThis);
