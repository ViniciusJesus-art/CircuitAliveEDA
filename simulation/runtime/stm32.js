/* STM32 functional SoC and sampled electrical adapter.
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Load cortex-m.js and stm32-devices.js first. All time is simulated time.
 */
(function(global) {
  'use strict';
  global.createDevice=function(config) {
    const profile=global.CircuitAliveSTM32.device(config.device,config.options?.deviceProfile),f4=profile.family==='stm32f427';
    // The typed-array constructor copies an array directly. Uint8Array.from
    // materializes an iterator temporary in QuickJS and exceeds the per-device
    // memory budget with a full 2 MiB F427 image.
    const options=config.options||{},pins=new Set(config.pins),original=new Uint8Array(config.firmware);
    const romBase=f4?0x1fff0000:0x1ffff000,romSize=f4?30720:2048;
    if(options.systemFirmware!==undefined&&(!Array.isArray(options.systemFirmware)||options.systemFirmware.length<8
      ||options.systemFirmware.length>romSize||options.systemFirmware.some(b=>!Number.isInteger(b)||b<0||b>255)))throw new Error('Invalid STM32 system-memory image');
    const systemROM=options.systemFirmware?new Uint8Array(options.systemFirmware):null;
    let bootMode=0;
    if(original.length>profile.flash)throw new Error('Firmware exceeds '+config.device+' Flash capacity');
    const supplyMin=options.supplyMin??2, supplyMax=options.supplyMax??3.6;
    if(!(config.clockHz>0)||!(supplyMin>0)||supplyMax<supplyMin)throw new Error('Invalid STM32 clock or supply range');
    let flash,ram,ccm,backupRam,backupPowered=false,cpu,now=0,confirmed=0,active=false,voltages=Object.create(null),events=[],queued=[],states=Object.create(null),analogLevels=new Map(),levels=Object.create(null);
    let rcc,gpio,syscfg,exti,system,enabled,pending,priorities,activeExceptions,systick,frequency,serial,alternate,analogDMA,timerBridge,systemRuntime,usb,ethernet,can,storage,media,protection,resetRequested=0;
    let powerMode='run',sleepStarted=0,standbyFlag=false;
    let peripheralDue=0,peripheralSettling=false,peripheralLast=-Infinity;
    let clockOrigin=0,clockCycles=0;
    let lastInputs=null,ioRevision=0,sampledRevision=-1,sensitivityRevision=-1,sensitive=false;
    const nativeStatus=new Uint32Array(2);
    const debugEnabled=options.gdbEnabled===1;
    let debugHalted=debugEnabled,debugStep=false,debugSkip=-1,debugReason='reset',debugFlash=null;
    const debugBreakpoints=new Set();
    const nativeCPU=!debugEnabled&&options.nativeCPU!==false&&typeof global.__circuitaliveCortexRun==='function'
      &&profile.flash<=2097152&&profile.sram<=262144&&profile.ccm<=65536?global.__circuitaliveCortexRun:null;
    let routingRevision=0,routeCache=new Map(),alternateRoutes=new Map(),driveRevisions=new Map(),inputRoutes=null,timerStatus=new Set();
    function invalidateRoutes(){++routingRevision;routeCache.clear();alternateRoutes.clear();inputRoutes=null;}
    let flashView,ramView,ccmView;
    let usbIncoming=[],usbCompleted=[],networkIncoming=[],networkLink={connected:false};
    const gpioPins=Array.from(pins).filter(p=>/^P[A-I](?:[0-9]|1[0-5])$/.test(p));
    const constantRails=new Set(options.constantInputs||[]);
    const staticInputs=new Set([...(options.constantInputs||[]),...(options.staticInputs||[]),...(options.scheduledInputs||[]),...(options.unconnectedPins||[])]);
    for(const pin of pins)if(!['VCC','GND','RESET','BOOT0','VDDA','VREF','VBAT'].includes(pin)
      &&(!gpioPins.includes(pin)||!profile.ports.includes(pin[1])))throw new Error('Unsupported '+config.device+' pin: '+pin);
    const readVoltage=p=>(voltages[p]??0)-(voltages.GND??0);
    const high=p=>readVoltage(p)>readVoltage('VCC')*.5;
    const emit=(pin,drive,time=now)=>{const level=drive===5?analogLevels.get(pin)??0:0;if(pins.has(pin)&&(states[pin]!==drive||levels[pin]!==level)){states[pin]=drive;levels[pin]=level;events.push({pin,drive,time,...(drive===5?{level}:{})});}};
    const unsupported=(kind,address)=>{throw new Error('Unsupported STM32 '+kind+' at 0x'+address.toString(16)+' (PC 0x'+(cpu?cpu.r[15].toString(16):'reset')+')');};
    function memory(address,size) {
      if(address<0x1000000){const mode=f4?syscfg?.[0]??bootMode:bootMode;
        const backing=mode===0?flash:mode===1?systemROM:mode===3?ram:null;
        if(backing&&address<=backing.length-size)return [backing,address,mode===3];}
      if(systemROM&&address>=romBase&&address-romBase<=systemROM.length-size)return [systemROM,address-romBase,false];
      if(address>=0x08000000&&address-0x08000000<=flash.length-size)return [flash,address-0x08000000,false];
      if(address>=0x20000000&&address-0x20000000<=ram.length-size)return [ram,address-0x20000000,true];
      if(ccm.length&&address>=0x10000000&&address-0x10000000<=ccm.length-size)return [ccm,address-0x10000000,true];
      if(f4&&address>=0x40024000&&address-0x40024000<=4096-size){
        if(!peripheralEnabled('ahb',18))unsupported('clock-gated backup SRAM',address);return [backupRam,address-0x40024000,true];}
      return null;
    }
    function load(view,offset,size){return size===4?view.getUint32(offset,true):size===2?view.getUint16(offset,true):view.getUint8(offset);}
    function read(address,size) {
      // Instruction fetch and ordinary SRAM loads dominate firmware execution.
      // Read the existing backing store without allocating a region tuple.
      address>>>=0;
      if(address>=0x08000000&&address-0x08000000<=flash.length-size)return load(flashView,address-0x08000000,size);
      if(address>=0x20000000&&address-0x20000000<=ram.length-size)return load(ramView,address-0x20000000,size);
      if(ccm.length&&address>=0x10000000&&address-0x10000000<=ccm.length-size)return load(ccmView,address-0x10000000,size);
      if(address<flash.length&&size<=flash.length-address&&(f4?(syscfg?.[0]??bootMode):bootMode)===0)return load(flashView,address,size);
      if(systemRuntime){const result=systemRuntime.optionMemory(address,size);if(result)return result.value;}
      if(f4&&address<0x1000000&&syscfg?.[0]===2)return read(0x60000000+address,size);
      if(storage){const result=storage.memory(address,size);if(result)return result.value;}
      address>>>=0;const region=memory(address,size);
      if(region){let v=0;for(let i=0;i<size;i++)v|=region[0][region[1]+i]<<(8*i);return v>>>0;}
      if(address>=0x22000000&&address<0x24000000&&size===4){const offset=address-0x22000000;return (read(0x20000000+(offset>>>5),1)>>>((offset>>>2)&7))&1;}
      if(address>=0x42000000&&address<0x44000000&&size===4){const offset=address-0x42000000;return (read(0x40000000+(offset>>>5),1)>>>((offset>>>2)&7))&1;}
      if((address&3)+size>4)unsupported('unaligned peripheral read',address);
      return ((readRegister((address&~3)>>>0)>>>((address&3)*8))& (size===4?0xffffffff:2**(size*8)-1))>>>0;
    }
    function write(address,value,size) {
      address>>>=0;value>>>=0;
      if(systemRuntime?.optionMemory(address,size,value))return;
      if(f4&&address<0x1000000&&syscfg?.[0]===2){write(0x60000000+address,value,size);return;}
      if(storage&&storage.memory(address,size,value))return;
      // Exception stacking and FPU fallback use the same SRAM backing store as
      // native blocks. Avoid allocating a region tuple for each stacked word.
      let view,offset;
      if(address>=0x20000000&&address-0x20000000<=ram.length-size){view=ramView;offset=address-0x20000000;}
      else if(ccm.length&&address>=0x10000000&&address-0x10000000<=ccm.length-size){view=ccmView;offset=address-0x10000000;}
      if(view){
        if(size===4)view.setUint32(offset,value,true);else if(size===2)view.setUint16(offset,value,true);else view.setUint8(offset,value);
        cpu.exclusive=null;return;
      }
      const region=memory(address,size);
      if(region){if(!region[2]){if(region[0]===flash)systemRuntime.program(0x08000000+region[1],value,size);return;}for(let i=0;i<size;i++)region[0][region[1]+i]=(value>>>(i*8))&255;cpu.exclusive=null;return;}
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
      clockOrigin=now;clockCycles=0;
    }
    function busFrequency(bus){if(bus==='ahb')return frequency;const bits=(rcc[f4?8:4]>>>(bus==='apb2'?(f4?13:11):(f4?10:8)))&7;return frequency/(bits<4?1:1<<(bits-3));}
    function peripheralEnabled(bus,bit){return powerMode==='run'&&!!(rcc[bus==='ahb3'?0x38:bus==='ahb2'?0x34:bus==='ahb'?(f4?0x30:0x14):bus==='apb2'?(f4?0x44:0x18):(f4?0x40:0x1c)]&(1<<bit));}
    function routePins(name,role){const key=name+':'+role;if(routeCache.has(key))return routeCache.get(key);
      const route=profile.routes[name];if(!route||!Array.isArray(route[role]))return [];let candidates=route[role];
      if(!f4){const map=syscfg[4]??0;let selection=0;
        if(name==='SPI1')selection=map&1;else if(name==='I2C1')selection=(map>>1)&1;
        else if(name==='USART1')selection=(map>>2)&1;else if(name==='USART2')selection=(map>>3)&1;
        else if(name==='USART3')selection=((map>>4)&3)===3?2:((map>>4)&3)===1?1:0;
        else if(name==='TIM1')selection=((map>>6)&3)===3?2:((map>>6)&3)===1?1:0;
        else if(name==='TIM2'){const remap=(map>>8)&3;selection=['ch1','ch2','etr'].includes(role)?(remap&1):((remap>>1)&1);}
        else if(name==='TIM3')selection=((map>>10)&3)===3?2:((map>>10)&3)===2?1:0;
        else if(name==='TIM4')selection=(map>>12)&1;
        else if(name==='CAN1')selection=((map>>>13)&3)===3?2:((map>>>13)&3)===2?1:0;
        candidates=[candidates[selection]];
      }
      const result=candidates.filter(pin=>{if(!pin||!pins.has(pin))return false;const index=profile.ports.indexOf(pin[1]),bit=+pin.slice(2);if(index<0||!portEnabled(index))return false;
        const g=gpio[index];if(f4)return ((g[0]>>>(bit*2))&3)===2&&((g[bit<8?0x20:0x24]>>>((bit&7)*4))&15)===(route.afs?.[pin]??route.af);
        const cfg=(g[bit<8?0:4]>>>((bit&7)*4))&15;return (cfg&3)?(cfg>>2)>=2:true;
      });
      routeCache.set(key,result);return result;
    }
    function alternateDrive(pin){let keys=alternateRoutes.get(pin);if(!keys){keys=[];for(const key of alternate.keys()){
        const split=key.lastIndexOf(':');if(routePins(key.slice(0,split),key.slice(split+1)).includes(pin))keys.push(key);}
        alternateRoutes.set(pin,keys);}
      // F1 has a shared AF output selector rather than an AFR number. An
      // inactive function publishing Hi-Z must not hide an enabled peer on the
      // same pad (USART1.CK and TIM1.CH1 both use PA8, for example).
      for(const key of keys){const value=alternate.get(key);if(value)return value;}
      return keys.length?0:null;}
    function knownAlternate(pin){for(const [name,route] of Object.entries(profile.routes))for(const role of Object.keys(route))if(role!=='af'&&routePins(name,role).includes(pin))return true;return false;}
    const peripheralEnv={f4,profile,pins,options,hseHz:config.clockHz,now:()=>now,frequency:busFrequency,enabled:peripheralEnabled,irq,
      routed:(name,role,pin)=>pin?routePins(name,role).includes(pin):routePins(name,role).length>0,
      changed:(name,role,changes)=>routePins(name,role).some(pin=>changes.has(pin)),
      ethernetRMII:()=>!!(syscfg[4]&0x800000),
      audioFrequency:kind=>{const pll=rcc[kind==='sai'?0x88:0x84]??0x20003000,m=(rcc[4]??0x24003010)&63,n=(pll>>>6)&511,q=(pll>>>24)&15,r=(pll>>>28)&7;
        const source=(rcc[4]&0x400000)?config.clockHz:profile.hsiHz;return source/Math.max(2,m)*Math.max(50,n)/Math.max(2,kind==='sai'?q:r);},
      read:(name,role)=>{const mapped=routePins(name,role);return mapped.length?high(mapped[0]):false;},
      drive:(name,role,value,time)=>{const key=name+':'+role;
        if(alternate.has(key)&&alternate.get(key)===value&&driveRevisions.get(key)===routingRevision)return;
        if(!alternate.has(key))alternateRoutes.clear();alternate.set(key,value);driveRevisions.set(key,routingRevision);
        for(const pin of routePins(name,role))emit(pin,portDrive(profile.ports.indexOf(pin[1]),+pin.slice(2)),time);},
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
      const pin='P'+profile.ports[index]+bit;
      if(f4){const mode=(g[0]>>>(bit*2))&3,pull=(g[0xc]>>>(bit*2))&3,peripheral=mode===2?alternateDrive(pin):null;
        if(mode===1)return g[0x14]&mask?(g[4]&mask?0:2):1;
        if(mode===2){const af=(g[bit<8?0x20:0x24]>>>((bit&7)*4))&15;
          const debug=af===0&&(index===0&&bit>=13||index===1&&(bit===3||bit===4));
          if(peripheral!==null){const drive=(g[4]&mask)&&peripheral===2?0:peripheral;return drive|| (pull===1?3:pull===2?4:0);}
          if(!debug&&!knownAlternate(pin))unsupported('alternate GPIO function',profile.gpio+index*profile.gpioStride);return pull===1?3:pull===2?4:0;}
        return mode===3?(analogLevels.has(pin)?5:0):pull===1?3:pull===2?4:0;
      }
      const cfg=(g[bit<8?0:4]>>>((bit&7)*4))&15,mode=cfg&3,cnf=cfg>>2,output=!!(g[0xc]&mask),peripheral=mode&&cnf>=2?alternateDrive(pin):null;
      if(mode){if(cnf>=2){if(peripheral!==null)return cnf===3&&peripheral===2?0:peripheral;
          if(!knownAlternate(pin))unsupported('alternate GPIO function',profile.gpio+index*profile.gpioStride);return 0;}return output?(cnf===1?0:2):1;}
      return cnf===2?(output?3:4):0;
    }
    function publishGPIO(index,mask=65535) {const letter=profile.ports[index];for(let bit=0;bit<16;bit++)if((mask&(1<<bit))&&pins.has('P'+letter+bit))emit('P'+letter+bit,portDrive(index,bit));}
    function irq(number) {pending.add(number);if(cpu)cpu.event=true;if(powerMode!=='run'&&(number<16||enabled.has(number)))wake();}
    function shiftTime(node,delta,seen=new Set()){
      if(!node||typeof node!=='object'||seen.has(node)||ArrayBuffer.isView(node))return;seen.add(node);
      const fields=new Set(['next','last','idleAt','deadline','time','at','end','start','expires','lastTime']);
      for(const key of Object.keys(node)){if(['r','regs','config','profile','options','frame','data','pins'].includes(key))continue;
        const value=node[key];if(fields.has(key)&&typeof value==='number'&&Number.isFinite(value))node[key]=value+delta;
        else if(typeof value==='object')shiftTime(value,delta,seen);}
    }
    function wake(){if(powerMode==='run')return;const previous=powerMode;powerMode='run';
      if(previous==='standby'){ram.fill(0);ccm.fill(0);standbyFlag=true;resetRequested|=0x80000000;return;}
      const duration=Math.max(0,now-sleepStarted);
      systemRuntime?.resumeClocks?.(duration);storage?.resumeClocks?.(duration);media?.resumeClocks?.(duration);
      for(const module of [serial,timerBridge,analogDMA,can,media])if(module?.units)for(const unit of module.units)shiftTime(unit,duration);
      if(analogDMA){for(const controller of analogDMA.controllers)shiftTime(controller,duration);for(const adc of analogDMA.adcs)shiftTime(adc,duration);}
      rcc[0]|=3;rcc[f4?8:4]&=~15;clocks();cpu.sleeping=false;system[0x40007004]=(system[0x40007004]??0)|1;peripheralDue=0;
    }
    function sleep(){if(!(system[0xd10]&4))return;
      for(const number of pending)if(number<16||enabled.has(number)){cpu.sleeping=false;return;}
      sleepStarted=now;powerMode=(system[0x40007000]&2)?'standby':'stop';
      if(systemRuntime?.resetsOnSleep(powerMode==='standby')){resetRequested|=0x80000000;return;}
      if(powerMode==='standby'){for(const pin of gpioPins)emit(pin,0);if((system[0x40007004]&256)&&high('PA0'))wake();}
    }
    function priority(number) {return number===2?-2:number===3?-1:priorities[number]??0;}
    function preemptionPriority(value){if(value<0||value===256)return value;const bits=Math.min(4,7-((system[0xd0c]>>8)&7));return value>>>(8-bits);}
    function peripheralInterrupts(){nativeStatus[0]=0;for(const unit of serial.units)unit.flags();for(const adc of analogDMA.adcs)adc.flags();for(const timer of timerBridge.units)timer.flags();systemRuntime.interrupts();if(ethernet)ethernet.flags();can?.flags();storage?.flags();media?.flags();}
    function serviceInterrupt() {
      if(!pending.size)return 0;
      const current=cpu.ipsr?preemptionPriority(priority(cpu.ipsr)):256;let selected=0,best=256;
      for(const number of pending){if(number>=16&&!enabled.has(number))continue;
        if(powerMode!=='run')wake();cpu.sleeping=false;
        const p=priority(number),preemption=preemptionPriority(p);if(cpu.faultmask&&number!==2||cpu.primask&&number>=4||cpu.basepri&&preemption>=preemptionPriority(cpu.basepri)&&number>=4)continue;
        if(preemption<current&&(p<best||p===best&&(!selected||number<selected))){selected=number;best=p;}}
      if(selected){pending.delete(selected);activeExceptions.add(selected);cpu.exception(selected,system[0xd08]);return 12;}return 0;
    }
    function sampleEXTI(previous) {
      for(let bit=0;bit<16;bit++){
        if(!((exti[8]|exti[12])&(1<<bit)))continue;
        const select=(syscfg[(f4?8:8)+((bit>>2)*4)]>>>((bit&3)*4))&15;
        if(select>=profile.ports.length)continue;const pin='P'+profile.ports[select]+bit;
        if(!pins.has(pin))continue;const before=previous[pin],after=high(pin);
        if(before===undefined||before===after)continue;
        if((after?exti[8]:exti[12])&(1<<bit)){exti[0x14]|=1<<bit;peripheralEnv.trigger('EXTI'+bit,confirmed);if(exti[4]&(1<<bit)){cpu.event=true;cpu.sleeping=false;wake();}if(exti[0]&(1<<bit))irq(16+(bit<5?6+bit:bit<10?23:40));}
      }
    }
    function extiLevels(){const previous=Object.create(null);for(let bit=0;bit<16;bit++)if((exti[8]|exti[12])&(1<<bit)){
      const port=(syscfg[8+(bit>>2)*4]>>>((bit&3)*4))&15;
      if(port<profile.ports.length){const pin='P'+profile.ports[port]+bit;if(pins.has(pin))previous[pin]=high(pin);}}
      return previous;}
    function inputSubscribers(){if(inputRoutes)return inputRoutes;
      const serialPins=new Set(),timerPins=new Set();
      for(const [units,target] of [[serial.units,serialPins],[timerBridge.units,timerPins]])for(const unit of units){
        const route=profile.routes[unit.name];if(route)for(const role of Object.keys(route))if(Array.isArray(route[role]))
          for(const pin of routePins(unit.name,role))target.add(pin);
      }
      return inputRoutes={serial:serialPins,timers:timerPins};
    }
    function inputSensitive(){if(sensitivityRevision!==ioRevision){sensitivityRevision=ioRevision;sensitive=computeInputSensitivity();}return sensitive;}
    function computeInputSensitivity(){
      const changes=pin=>pins.has(pin)&&!staticInputs.has(pin);
      if(powerMode==='standby'&&(system[0x40007004]&256)&&changes('PA0'))return true;
      if(can?.units.some(u=>u.on())||media?.inputSensitive?.())return true;
      for(let bit=0;bit<16;bit++)if((exti[0]|exti[8]|exti[12])&(1<<bit)){
        const port=(syscfg[8+(bit>>2)*4]>>>((bit&3)*4))&15;
        if(port<profile.ports.length&&changes('P'+profile.ports[port]+bit))return true;
      }
      for(const unit of serial.units)if(unit.on()){
        const route=profile.routes[unit.name];if(route)for(const role of Object.keys(route))
          if(role!=='af'&&role!=='afs'&&routePins(unit.name,role).some(changes))return true;
      }
      for(const timer of timerBridge.units)if(timer.on()&&(timer.external()||(timer.r[8]&7)||timer.channels&&timer.cc.some((_,ch)=>timer.input(ch))||timer.advanced&&(timer.r[68]&0x1000)))
        for(const role of ['ch1','ch2','ch3','ch4','etr','bkin'])if(routePins(timer.name,role).some(changes))return true;
      for(const adc of analogDMA.adcs)if(adc.on())for(const channel of adc.sequence(false).concat(adc.sequence(true))){
        if(channel>=16)continue;
        const pin=adc.index===2&&channel>=4&&channel<=9?['PF6','PF7','PF8','PF9','PF10','PF3'][channel-4]
          :adc.index===2&&channel>=14?['PF4','PF5'][channel-14]:channel<8?'PA'+channel:channel<10?'PB'+(channel-8):'PC'+(channel-10);
        if(changes(pin))return true;
      }
      return false;
    }
    function sync(time,fromCPU=false) {
      let delta=time-now;if(delta<0)delta=0;
      if(powerMode==='run'&&(systick.control&1)){const hz=frequency/((systick.control&4)?1:8),ticks=delta*hz+systick.fraction;
        // Absolute timestamps lose sub-ULP fractions as a run gets longer.
        // Scale the tick rounding tolerance to that timestamp precision, so a
        // WFI wake-up cannot round to now forever just short of a counter tick.
        const roundoff=Math.max(1e-8,4*Number.EPSILON*Math.max(Math.abs(time),Math.abs(now))*hz);
        const whole=Math.floor(ticks+roundoff);systick.fraction=ticks-whole;
        if(whole){const remaining=systick.value||systick.load+1;
          if(whole>=remaining){systick.countflag=true;if(systick.control&2)irq(15);
            const period=systick.load+1,phase=(whole-remaining)%period;systick.value=phase?period-phase:0;}
          else systick.value=remaining-whole;}}
      now=time;
      if(!fromCPU){clockOrigin=time;clockCycles=0;}
      if(options.eagerPeripherals&&timerBridge)timerBridge.advance(time);
      if(options.eagerPeripherals||time+1e-15>=peripheralDue)settlePeripherals(time);
    }
    function cpuTime(cycles){clockCycles+=cycles;sync(clockOrigin+clockCycles/frequency,true);}
    function peripheralDeadline() {
      if(powerMode!=='run')return systemRuntime?.next()??Infinity;
      let next=Infinity;
      if(serial)next=serial.next();
      if(analogDMA)next=Math.min(next,analogDMA.next());
      if(timerBridge)next=Math.min(next,timerBridge.next());
      if(systemRuntime)next=Math.min(next,systemRuntime.next());
      if(usb)next=Math.min(next,usb.next());
      if(ethernet)next=Math.min(next,ethernet.next());
      if(can)next=Math.min(next,can.next());if(storage)next=Math.min(next,storage.next());if(media)next=Math.min(next,media.next());
      return next;
    }
    function settlePeripherals(time) {
      if(peripheralSettling)return;
      nativeStatus[0]=0;
      peripheralSettling=true;
      try {
        if(powerMode!=='run'){systemRuntime?.advance(time);peripheralDue=peripheralDeadline();return;}
        if(timerBridge)timerBridge.advance(time,!options.eagerPeripherals);
        if(serial)serial.advance(time);
        if(analogDMA)analogDMA.advance(time);
        if(systemRuntime)systemRuntime.advance(time);
        if(usb)usb.advance(time);
        if(ethernet)ethernet.advance(time);
        can?.advance(time);storage?.advance(time);media?.advance(time);
        peripheralLast=time;
        peripheralDue=peripheralDeadline();
      } finally {peripheralSettling=false;}
    }
    function nextPeripheral() {
      if(peripheralDue<=now)settlePeripherals(now);
      let next=Math.max(now,peripheralDue);
      if(powerMode==='run'&&(systick.control&1))next=Math.min(next,now+((systick.value||systick.load+1)-systick.fraction)*((systick.control&4)?1:8)/frequency);
      return next;
    }
    // Counters and side-effecting MMIO reads/writes observe current time even
    // between scheduled events. DMA may recursively access peripheral registers.
    function readRegister(address) {
      if(options.eagerPeripherals||peripheralDue<=now+1e-15)settlePeripherals(now);
      nativeStatus[0]=0;
      try {
        const value=readRegisterRaw(address);
        // Once a real USART/SPI status read has performed its clearing/latch
        // effects, repeated status reads are idempotent until a hardware event,
        // input sample or peripheral write changes the state.
        const repeat=serial.repeatableRead(address);
        if(repeat!==null){nativeStatus[0]=address;nativeStatus[1]=repeat;}
        return value;
      } finally {peripheralDue=peripheralDeadline();}
    }
    function writeRegister(address,value,mask) {
      nativeStatus[0]=0;
      if(peripheralLast!==now)settlePeripherals(now);
      // RCC may change timer frequency/gating even when another peripheral
      // settled at this same instant. Finish the old timer epoch first.
      if(timerBridge&&address>=profile.rcc&&address<profile.rcc+0x100)timerBridge.advance(now);
      const gpioAddress=address>=profile.gpio&&address<profile.gpio+profile.ports.length*profile.gpioStride;
      const offset=(address-profile.gpio)%profile.gpioStride;
      const dataWrite=gpioAddress&&(f4?[0x14,0x18]:[0xc,0x10,0x14]).includes(offset);
      if(!dataWrite&&!timerStatus.has(address)&&!(address>=0xe000e000&&address<0xe0010000)
          &&!(f4&&address>=0x40007408&&address<=0x40007428))++ioRevision;
      // Settle the old configuration first, then invalidate before installing
      // the new one. Otherwise a final timer edge can cache the previous route.
      if(address>=profile.rcc&&address<profile.rcc+0x100||gpioAddress&&!dataWrite
        ||address>=profile.syscfg&&address<profile.syscfg+0x20)invalidateRoutes();
      try {writeRegisterRaw(address,value,mask);} finally {peripheralDue=0;}
    }
    function outputDataWrite(address){
      address=(address&~3)>>>0;
      if(address>=profile.gpio&&address<profile.gpio+gpio.length*profile.gpioStride)
        return (f4?[0x14,0x18]:[0xc,0x10,0x14]).includes((address-profile.gpio)%profile.gpioStride);
      if(timerStatus.has(address))return true;
      return f4&&address>=0x40007408&&address<=0x40007428
        &&constantRails.has('GND')&&constantRails.has('VCC')
        &&constantRails.has(pins.has('VREF')?'VREF':pins.has('VDDA')?'VDDA':'VCC');
    }
    const merge=(old,value,mask)=>((old&~mask)|(value&mask))>>>0;
    function readRegisterRaw(address) {
      for(const module of [protection,can,storage,media])if(module){const result=module.read(address);if(result)return result.value;}
      if(ethernet){const result=ethernet.read(address);if(result)return result.value;}
      if(usb){const result=usb.read(address);if(result)return result.value;}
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
      if(address===0x40007000||address===0x40007004)return (system[address]??0)|(address===0x40007004&&standbyFlag?2:0);
      if(address===0xe000e010){const v=systick.control|(systick.countflag?65536:0);systick.countflag=false;return v;}
      if(address===0xe000e014)return systick.load;if(address===0xe000e018)return systick.value;
      if(address===0xe000e01c)return 0; // no external reference calibration
      if(address===0xe000ed00)return f4?0x410fc241:0x411fc231;
      if(address===0xe000e004)return Math.ceil(profile.interrupts/32)-1;
      if(address===0xe000ed04){let v=cpu.ipsr;if(pending.has(15))v|=1<<26;if(pending.has(14))v|=1<<28;return v>>>0;}
      if(address===0xe000ed0c)return 0xfa050000|(system[0xd0c]&0x700);
      if(address===0xe000ed24){let value=(system[0xd24]??0)&0x70000;
        for(const [number,bit] of [[4,0],[5,1],[6,3],[11,7],[12,8],[14,10],[15,11]])if(activeExceptions.has(number))value|=1<<bit;
        for(const [number,bit] of [[6,12],[4,13],[5,14],[11,15]])if(pending.has(number))value|=1<<bit;return value;}
      if(address>=0xe000ed08&&address<=0xe000ed24)return system[address-0xe000e000]??0;
      if(address===0xe000ed88)return system[0xd88]??0;
      if(f4&&address===0xe000ef34)return cpu.fpccr;
      if(f4&&address===0xe000ef38)return cpu.fpcar??0;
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
    function writeRegisterRaw(address,value,mask) {
      for(const module of [protection,can,storage,media])if(module?.write(address,value,mask))return;
      if(ethernet&&ethernet.write(address,value,mask))return;
      if(usb&&usb.write(address,value,mask))return;
      if(serial&&serial.write(address,value,mask))return;
      if(analogDMA&&analogDMA.write(address,value,mask)){
        // A newly configured DMA channel may consume an already asserted
        // USART/SPI request. ADC/DAC register writes cannot enable that path.
        if(analogDMA.isDMAAddress(address))serial.refresh();return;
      }
      if(timerBridge&&timerBridge.write(address,value,mask,!peripheralSettling))return;
      if(systemRuntime&&systemRuntime.write(address,value,mask))return;
      if(address>=profile.rcc&&address<profile.rcc+(f4?0x98:0x30)){
        const offset=address-profile.rcc,v=merge(rcc[offset]??0,value,mask);
        if(offset===0){rcc[0]=(v&~0x2a020002)|((v&1)?2:0)|((v&0x10000)?0x20000:0)|((v&0x1000000)?0x2000000:0)|(f4&&(v&0x4000000)?0x8000000:0)|(f4&&(v&0x10000000)?0x20000000:0);}
        else if(offset===(f4?8:4)){rcc[offset]=(v&~12)|((v&3)<<2);clocks();}
        else if(offset===(f4?0x70:0x20)){rcc[offset]=(v&~2)|((v&1)?2:0);if((v&0x10000)&&systemRuntime)systemRuntime.resetBackup();}
        else if(offset===(f4?0x74:0x24))rcc[offset]=(v&~0xfd000002)|((v&1)?2:0)|((v&0x1000000)?0:((rcc[offset]??0)&0xfc000000));
        else rcc[offset]=v;
        if(offset===(f4?0x30:0x18))for(let i=0;i<gpio.length;i++)publishGPIO(i);
        if(ethernet&&offset===0x10&&(v&(1<<25)))ethernet.reset();
        const resetOffset=f4?0x10:0x0c;if(offset===resetOffset)for(let i=0;i<gpio.length;i++)if(v&(1<<(f4?i:i+2))){resetPort(i);publishGPIO(i);}
        if(usb&&((!f4&&offset===0x10&&(v&(1<<23)))||(f4&&offset===0x14&&(v&128))))usb.reset();
        if(serial){serial.refresh();if(offset===(f4?0x20:0x10))serial.reset('apb1',v);if(offset===(f4?0x24:0xc))serial.reset('apb2',v);}
        if(timerBridge){timerBridge.refresh();if(offset===(f4?0x20:0x10))timerBridge.reset('apb1',v);if(offset===(f4?0x24:0xc))timerBridge.reset('apb2',v);}
        if(analogDMA){if(offset===(f4?0x20:0x10))analogDMA.reset('apb1',v);if(offset===(f4?0x24:0xc))analogDMA.reset('apb2',v);if(f4&&offset===0x10)analogDMA.reset('ahb',v);}
        for(const module of [can,storage,media])if(module){for(const [bus,off] of [['apb1',f4?0x20:0x10],['apb2',f4?0x24:0xc],['ahb',f4?0x10:-1],['ahb2',f4?0x14:-1],['ahb3',f4?0x18:-1]])if(offset===off)module.reset(bus,v);module.refresh?.();}
        return;
      }
      for(let index=0;index<gpio.length;index++)if(address>=profile.gpio+index*profile.gpioStride&&address<profile.gpio+index*profile.gpioStride+(f4?0x2c:0x1c)){
        if(!portEnabled(index))return;const offset=address-profile.gpio-index*profile.gpioStride,g=gpio[index],v=value&mask,odr=f4?0x14:0xc,before=g[odr];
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
        publishGPIO(index,(f4?[0x14,0x18]:[0xc,0x10,0x14]).includes(offset)?before^g[odr]:65535);return;
      }
      if(address>=profile.syscfg&&address<profile.syscfg+0x20){const off=address-profile.syscfg;
        if(!f4&&off===0&&value)unsupported('AFIO event output',address);syscfg[off]=merge(syscfg[off]??0,value,mask);
        if(f4&&off===0)syscfg[off]&=3;return;}
      if(address>=profile.exti&&address<=profile.exti+0x14){const off=address-profile.exti,v=value&mask;
        if(off===0x14)exti[off]&=~v;else if(off===0x10){exti[0x14]|=v;for(let bit=0;bit<16;bit++)if(v&exti[0]&(1<<bit))irq(16+(bit<5?6+bit:bit<10?23:40));}
        else exti[off]=merge(exti[off]??0,value,mask);return;}
      if(address===profile.flashControl){system.flashACR=merge(system.flashACR,value,mask);return;}
      if(address===0x40007000||address===0x40007004){system[address]=merge(system[address]??0,value,address===0x40007004?mask&0x300:mask);
        if(address===0x40007000){if(value&4)system[0x40007004]&=~1;if(value&8)standbyFlag=false;system[address]&=~12;}
        // Ideal regulator ready/overdrive ready for the Cube clock startup path.
        if(f4){system[0x40007004]=((system[0x40007004]??0)&~0x34000)|((system[0x40007000]&0x4000)?0x4000:0)|((system[0x40007000]&0x10000)?0x10000:0)|((system[0x40007000]&0x20000)?0x20000:0);}return;}
      if(address===0xe000e010){systick.control=merge(systick.control,value,mask)&7;return;}
      if(address===0xe000e014){systick.load=merge(systick.load,value,mask)&0xffffff;return;}
      if(address===0xe000e018){systick.value=0;systick.fraction=0;systick.countflag=false;return;}
      if(address===0xe000ed04){if(value&(1<<25))pending.delete(15);if(value&(1<<26))irq(15);if(value&(1<<27))pending.delete(14);if(value&(1<<28))irq(14);return;}
      if(address===0xe000ed0c){if((value>>>16)!==0x5fa)return;if(value&4){resetRequested|=0x10000000;return;}system[0xd0c]=value&0x700;return;}
      if(address===0xe000ed08){system[0xd08]=value&0xffffff80;return;}
      if(f4&&address===0xe000ef34){cpu.fpccr=(cpu.fpccr&1)|(merge(cpu.fpccr,value,mask)&0xc0000000);return;}
      if(f4&&address===0xe000ef3c){cpu.fpdscr=merge(cpu.fpdscr,value,mask)&0x07c00000;return;}
      if(address>=0xe000ed18&&address<=0xe000ed20){for(let i=0;i<4;i++)if(mask&(255<<(i*8)))priorities[4+address-0xe000ed18+i]=(value>>>(i*8))&0xf0;system[address-0xe000e000]=merge(system[address-0xe000e000]??0,value,mask);return;}
      if(address===0xe000ed10||address===0xe000ed14||address===0xe000ed24||address===0xe000ed88){
        if(address===0xe000ed24){mask&=0x7f000;for(const [number,bit] of [[6,12],[4,13],[5,14],[11,15]])if(mask&(1<<bit)){if(value&(1<<bit))pending.add(number);else pending.delete(number);}}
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
      powerMode='run';
      if(session)standbyFlag=false;
      nativeStatus[0]=0;
      ++ioRevision;
      invalidateRoutes();driveRevisions.clear();
      const resetFlags=session?0x0c000000:((rcc?.[f4?0x74:0x24]??0)&0xfc000000)|reason;
      const retained=!session&&systemRuntime?systemRuntime.retain():null;resetRequested=0;
      const backupRcc=session?0:rcc?.[f4?0x70:0x20]??0;
      if(session){flash=new Uint8Array(profile.flash);flash.fill(255);flash.set(original);ram=new Uint8Array(profile.sram);ccm=new Uint8Array(profile.ccm);backupRam=new Uint8Array(f4?4096:0);backupPowered=false;
        flashView=new DataView(flash.buffer);ramView=new DataView(ram.buffer);ccmView=new DataView(ccm.buffer);}
      rcc=Object.create(null);rcc[0]=0x83;rcc[f4?8:4]=0;if(f4){rcc[4]=0x24003010;rcc[0x30]=0x100000;rcc[0x40]=0;rcc[0x44]=0;}else{rcc[0x14]=0x14;rcc[0x18]=0;rcc[0x1c]=0;}
      rcc[f4?0x74:0x24]=resetFlags;
      rcc[f4?0x70:0x20]=backupRcc;
      gpio=[];for(let i=0;i<profile.ports.length;i++)resetPort(i);
      bootMode=pins.has('BOOT0')&&high('BOOT0')?(high('PB2')?3:1):0;
      if(active&&bootMode===1&&!systemROM)throw new Error('STM32 system-memory boot requires an explicit systemFirmware image');
      syscfg=Object.create(null);if(f4)syscfg[0]=bootMode;
      exti=Object.create(null);system={0xd08:0,0xd0c:0,0xd14:0x200,flashACR:0};
      enabled=new Set();pending=new Set();activeExceptions=new Set();priorities=Object.create(null);
      systick={control:0,load:0,value:0,fraction:0,countflag:false};
      frequency=profile.hsiHz;
      clockOrigin=now;clockCycles=0;
      alternate=new Map();analogLevels=new Map();serial=global.createSTM32Serial(peripheralEnv);analogDMA=global.createSTM32AnalogDMA(peripheralEnv);timerBridge=global.createSTM32Timers(peripheralEnv);
      timerStatus=new Set(timerBridge.units.map(t=>t.base+16));
      systemRuntime=global.createSTM32System(peripheralEnv,retained);
      if(usb&&!session){usbCompleted.push(...usb.exchange([{id:0,type:1}]));
        for(let i=0;i<4;i++){const complete=usb.exchange([]);if(!complete.length)break;usbCompleted.push(...complete);}}
      usb=global.createSTM32USB?.(peripheralEnv);
      ethernet=global.createSTM32Ethernet?.(peripheralEnv);
      can=global.createSTM32CAN?.(peripheralEnv);media=global.createSTM32Media?.(peripheralEnv);
      if(session||!storage)storage=global.createSTM32Storage?.(peripheralEnv);else storage.resetAll?.();
      protection=global.createSTM32Protection?.(peripheralEnv);
      peripheralDue=0;peripheralLast=-Infinity;
      const check=(a,n,w,x)=>{if(!protection)return;protection.check(a,n,w,x,!!cpu?.ipsr||!(cpu?.control&1),cpu?.ipsr??0);
        if(!x&&n>1&&(a&(n-1))&&(system[0xd14]&8))protection.fault('usage',1<<24,a);};
      cpu=new global.CircuitAliveCortexM.CortexM({resetVector:0,read:(a,n)=>{check(a,n,false,false);return read(a,n);},write:(a,v,n)=>{check(a,n,true,false);write(a,v,n);},fetch:(a,n)=>{check(a,n,false,true);return read(a,n);},
        usageFault:(flags,address)=>protection?.fault('usage',flags,address),
        sleep,divzero:()=>{if(protection&&(system[0xd14]&16))protection.fault('usage',1<<25,cpu.r[15]);},
        fpu:f4,dsp:f4,fpuAllowed:()=>{const access=(system[0xd88]??0)>>>20;
          return [access&3,(access>>>2)&3].every(level=>level===3||level===1&&(cpu.ipsr||!(cpu.control&1)));},
        validSP:sp=>(sp>=0x20000000&&sp<=0x20000000+ram.length)||(ccm.length&&sp>=0x10000000&&sp<=0x10000000+ccm.length),
        svc:()=>{activeExceptions.add(11);cpu.exception(11,system[0xd08]);},returned:number=>{activeExceptions.delete(number);peripheralInterrupts();if(!cpu.ipsr&&(system[0xd10]&2)){cpu.sleeping=true;sleep();}}});
      for(const pin of gpioPins)emit(pin,0);
    }
    function reset() {lastInputs=null;sampledRevision=-1;networkIncoming=[];networkLink={connected:false};usbIncoming=[];usbCompleted=[];now=confirmed=0;events=[];queued=[];states=Object.create(null);levels=Object.create(null);voltages=Object.create(null);active=false;debugHalted=debugEnabled;debugStep=false;debugSkip=-1;debugReason='reset';debugFlash=null;debugBreakpoints.clear();restart(true);events=[];}
    // Debug requests are admitted by the host only at a confirmed electrical
    // frontier. They never execute an instruction outside advance().
    function debugCommand(request) {
      if(!debugEnabled)return {error:'GDB debugging is disabled'};
      const fail=message=>{throw new Error(message);};
      const status=()=>({halted:debugHalted,reason:debugReason,pc:cpu.r[15],powered:active,
        fpu:f4,flashBytes:flash.length,ramBytes:ram.length,ccmBytes:ccm.length});
      const address=(value,size)=>{
        if(!Number.isInteger(value)||value<0||value>0xffffffff||!Number.isInteger(size)||size<0||size>8192||value+size>0x100000000)fail('Invalid debug address or size');
        return value;
      };
      const bytes=data=>{if(!Array.isArray(data)||data.length>8192||data.some(b=>!Number.isInteger(b)||b<0||b>255))fail('Invalid debug bytes');return data;};
      const registers=()=>{
        const r=Array.from(cpu.r);r.push(cpu.xpsr(),cpu.special(8)>>>0,cpu.special(9)>>>0,cpu.primask,cpu.basepri,cpu.faultmask,cpu.control);
        if(f4)r.push(...cpu.fp,cpu.fpscr>>>0);return r;
      };
      try {
        const op=request.operation;
        if(op==='status')return status();
        if(op==='halt'||op==='attach'||op==='disconnect'){
          debugHalted=true;debugStep=false;debugReason=op==='halt'?'interrupt':'attach';
          if(op!=='halt'){debugBreakpoints.clear();debugFlash=null;debugSkip=-1;}return status();
        }
        if(op==='continue'||op==='step'||op==='detach'){
          if(op==='detach'){debugBreakpoints.clear();debugFlash=null;}
          if(debugReason==='bkpt'){cpu.r[15]=(cpu.r[15]+2)>>>0;debugReason='resume';}
          debugSkip=debugBreakpoints.has(cpu.r[15])?cpu.r[15]:-1;
          debugHalted=false;debugStep=op==='step';clockOrigin=now;clockCycles=0;return status();
        }
        if(op==='reset'){
          // Keep simulation time, the loaded image, SRAM and breakpoint set.
          debugFlash=null;
          now=Math.max(now,confirmed);restart(false);queued.push(...events);events=[];
          debugHalted=true;debugStep=false;debugSkip=-1;debugReason='reset';return status();
        }
        if(op==='breakpoint'){
          const a=address(request.address,2)&~1;
          if(!memory(a,2))fail('Breakpoint must address executable memory');
          if(request.insert){if(debugBreakpoints.size>=256&&!debugBreakpoints.has(a))fail('Too many breakpoints');debugBreakpoints.add(a);}else debugBreakpoints.delete(a);
          return {};
        }
        if(!debugHalted)fail('Halt the CPU before accessing registers or memory');
        if(op==='registers')return {registers:registers()};
        if(op==='writeRegisters'){
          const values=request.registers,current=registers();
          if(!Array.isArray(values)||values.length!==current.length||values.some(v=>!Number.isInteger(v)||v<0||v>0xffffffff))fail('Invalid debug registers');
          for(let i=0;i<16;i++)cpu.r[i]=values[i];cpu.r[15]&=~1;
          cpu.setFlags(values[16]);cpu.it=((values[16]>>>25)&3)|((values[16]>>>8)&0xfc);cpu.ipsr=values[16]&511;
          // CONTROL must not switch stacks after r13 has been assigned.
          cpu.control=values[22]&(f4?7:3);cpu.msp=values[17]&~3;cpu.psp=values[18]&~3;
          if(cpu.ipsr||!(cpu.control&2))cpu.msp=cpu.r[13];else cpu.psp=cpu.r[13];
          cpu.primask=values[19]&1;cpu.basepri=values[20]&255;cpu.faultmask=values[21]&1;
          if(f4){cpu.fp.set(values.slice(23,55));cpu.fpscr=values[55];}
          cpu.exclusive=null;debugSkip=-1;return {};
        }
        if(op==='readMemory'){
          const a=address(request.address,request.size),data=[];
          if(systemRuntime.readProtected()&&((a<flash.length)||(a<0x08000000+flash.length&&a+request.size>0x08000000)))fail('Flash debug access is read protected');
          for(let i=0;i<request.size;i++)data.push(read(a+i,1));return {data};
        }
        if(op==='writeMemory'){
          const data=bytes(request.data),a=address(request.address,data.length),region=memory(a,data.length);
          if(!region||region[0]===backupRam||region[0]===systemROM)fail('Debugger writes require Flash, SRAM or CCM');
          if(region[0]===flash&&systemRuntime.readProtected())fail('Flash debug access is read protected');
          region[0].set(data,region[1]);cpu.exclusive=null;return {};
        }
        if(op==='flashErase'||op==='flashWrite'){
          if(systemRuntime.readProtected())fail('Flash debug access is read protected');
          const data=op==='flashWrite'?bytes(request.data):null;
          const size=data?data.length:request.size,a=request.address;
          if(!Number.isInteger(a)||!Number.isInteger(size)||size<1||a<0x08000000||a+size>0x08000000+flash.length)fail('Flash download is outside the target');
          if(!debugFlash)debugFlash=new Uint8Array(flash);
          if(data)debugFlash.set(data,a-0x08000000);else debugFlash.fill(255,a-0x08000000,a-0x08000000+size);
          return {};
        }
        if(op==='flashDone'){
          if(debugFlash){
            const view=new DataView(debugFlash.buffer),sp=view.getUint32(0,true),entry=view.getUint32(4,true);
            if(!(entry&1)||(sp&3)||!((sp>=0x20000000&&sp<=0x20000000+ram.length)||(ccm.length&&sp>=0x10000000&&sp<=0x10000000+ccm.length)))fail('Invalid downloaded reset vectors');
            flash.set(debugFlash);debugFlash=null;
            restart(false);queued.push(...events);events=[];debugReason='reset';debugSkip=-1;
          }return {};
        }
        fail('Unsupported debug operation');
      }catch(error){return {error:String(error.message||error)};}
    }
    function localFallback(){
      // These instruction classes cannot observe a pad or reconfigure an I/O
      // peripheral. Keep unknown encodings behind the electrical barrier.
      const pc=cpu.r[15],h=read(pc,2);
      const local=(a,size,store)=>{a>>>=0;
        return a>=0x20000000&&a-0x20000000<=ram.length-size
          ||ccm.length&&a>=0x10000000&&a-0x10000000<=ccm.length-size
          ||!store&&(a<flash.length&&a<=flash.length-size||a>=0x08000000&&a-0x08000000<=flash.length-size);};
      const localReturn=(value,stack)=>{
        if(!cpu.ipsr||value<0xffffffe0)return true;
        if(![0xfffffff1,0xfffffff9,0xfffffffd,...(f4?[0xffffffe1,0xffffffe9,0xffffffed]:[])].includes(value))return false;
        return local(value&4?cpu.psp:stack,value&16?32:104,false);
      };
      const internalLoad=a=>{
        a>>>=0;
        // Peripheral status/data are latched by the scheduled hardware model.
        // GPIO IDR and bit-band aliases read pads directly and must resample.
        if(a>=profile.gpio&&a<profile.gpio+gpio.length*profile.gpioStride)
          return ((a-profile.gpio)%profile.gpioStride&~3)!==(f4?0x10:8);
        return a>=0x40000000&&a<0x42000000||a>=0x50000000&&a<0x50040000
          ||a>=0xe000e000&&a<0xe0010000;
      };
      if((h&0xff00)===0xbf00)return true; // IT and architectural hints
      if((h&0xf800)<0xe800){
        const n=(h>>3)&7,m=(h>>6)&7;
        if(h<0x4400)return true;
        if((h&0xfc00)===0x4400){const op=(h>>8)&3,d=(h&7)|((h>>4)&8),source=(h>>3)&15;
          return op===1||op===3&&localReturn(cpu.r[source],cpu.r[13])||op!==3&&d!==15;}
        if((h&0xfe00)===0xbc00){
          let count=0;for(let bits=h&255;bits;bits&=bits-1)++count;
          const stack=cpu.r[13];if(!local(stack,(count+!!(h&256))*4,false))return false;
          return !(h&256)||localReturn(read(stack+count*4,4),stack+(count+1)*4);
        }
        if((h&0xf000)===0xa000||(h&0xff00)===0xb000||(h&0xf500)===0xb100
          ||(h&0xff00)===0xb200||(h&0xffe8)===0xb660||(h&0xff00)===0xba00
          ||(h&0xf000)===0xd000&&((h>>8)&15)<14||(h&0xf800)===0xe000)return true;
        if((h&0xe000)===0x6000)return ((h&0x800)?internalLoad:outputDataWrite)(cpu.r[n]+m*((h&0x1000)?1:4));
        if((h&0xf000)===0x8000)return ((h&0x800)?internalLoad:outputDataWrite)(cpu.r[n]+m*2);
        if((h&0xf000)===0x5000){const op=(h>>9)&7;return (op>=3?internalLoad:outputDataWrite)(cpu.r[n]+cpu.r[m]);}
        return false;
      }
      const lo=read(pc+2,2),n=h&15;
      if((h&0xf800)===0xf000&&(lo&0x8000)||(h&0xfa00)===0xf000||(h&0xfe00)===0xea00
          ||(h&0xfbf0)===0xf240||(h&0xfbf0)===0xf2c0||(h&0xfbf0)===0xf200||(h&0xfbf0)===0xf2a0)return true;
      if((h&0xfe00)===0xf800){
        const base=n===15?(pc+4)&~3:cpu.r[n];let address;
        if(h&128)address=base+(lo&4095);
        else if(n===15)address=base-(lo&4095);
        else if(lo&0x800)address=(lo&0x400)?base+((lo&0x200)?lo&255:-(lo&255)):base;
        else address=base+(cpu.r[lo&15]<<((lo>>4)&3));
        return ((h&16)?internalLoad:outputDataWrite)(address);
      }
      if((h&0xff00)===0xfa00||(h&0xff00)===0xfb00)return true; // register DSP/multiply/divide
      if((h&0xff00)===0xee00&&(lo&0xe00)===0xa00)return true; // register-only FPU
      if((h&0xfbf0)===0xf340||(h&0xfbf0)===0xf3c0||(h&0xfbf0)===0xf360)return true; // bitfields
      // VFP single-register transfers. Multiple-register and other coprocessor
      // encodings retain the conservative path.
      if((h&0xff20)===0xed00&&(lo&0xf00)===0xa00){
        const base=n===15?(pc+4)&~3:cpu.r[n],a=(base+((h&128)?1:-1)*(lo&255)*4)>>>0;
        return local(a,4,!(h&16));
      }
      // LDRD/STRD, excluding exclusive and table-branch encodings which take
      // precedence in the decoder.
      if((h&0xfe40)===0xe840&&(h&0xfff0)!==0xe850&&(h&0xfff0)!==0xe840
          &&!((h&0xfff0)===0xe8d0&&(lo&0xffe0)===0xf000)){
        const base=n===15?(pc+4)&~3:cpu.r[n],offset=(lo&255)*4*((h&128)?1:-1);
        return local((h&256)?(base+offset)>>>0:base,8,!(h&16));
      }
      return false;
    }
    function advance(deadline,inputs,adaptive,idle=false,immutable=false,held=false) {
      if(!Number.isFinite(deadline)||deadline<confirmed)throw new Error('Invalid STM32 deadline');
      events=[];
      // The host interns and freezes electrical snapshots. Reuse identical
      // samples until pads or peripheral configuration change. Mutable callers
      // retain the full sampling path, including in standalone JS tests.
      const sample=options.eagerPeripherals||inputs!==lastInputs||ioRevision!==sampledRevision||!immutable;
      let previous,changed,reconfigure=ioRevision!==sampledRevision;
      if(sample){
        previous=extiLevels();
        changed=new Set();
        for(let i=0;i<inputs.length;i++){const input=inputs[i];
          if(immutable&&lastInputs&&input===lastInputs[i])continue;
          if(voltages[input.pin]!==input.voltage){changed.add(input.pin);voltages[input.pin]=input.voltage;}}
        const supply=readVoltage('VCC'),powered=supply>=supplyMin&&supply<=supplyMax;
        const backupPower=powered||readVoltage('VBAT')>1.5;
        if(backupPowered&&!backupPower){backupRam.fill(0);systemRuntime.resetBackup();rcc[f4?0x70:0x20]=0;}
        backupPowered=backupPower;
        const resetHigh=!pins.has('RESET')||!Object.hasOwn(voltages,'RESET')||high('RESET');
        const run=powered&&resetHigh;
        if(run!==active){reconfigure=true;active=run;const saved=now;now=confirmed;if(run)restart(false);else for(const p of gpioPins)emit(p,0);now=Math.max(saved,confirmed);}
        lastInputs=inputs;sampledRevision=ioRevision;
      }
      if(!active){now=deadline;systemRuntime.advance(deadline);queued=[];confirmed=deadline;return events;}
      if(usbIncoming.length){usbCompleted.push(...usb.exchange(usbIncoming,confirmed));usbIncoming=[];peripheralDue=0;nativeStatus[0]=0;}
      if(ethernet){ethernet.exchange(networkIncoming,networkLink,-Infinity);networkIncoming=[];}
      if(sample){
        const full=reconfigure||!immutable||options.eagerPeripherals||changed.has('VCC')||changed.has('GND'),subscribers=full?null:inputSubscribers();
        const intersects=set=>{for(const pin of changed)if(set.has(pin))return true;return false;};
        let dispatched=full;
        if(full||Object.keys(previous).some(pin=>changed.has(pin))){sampleEXTI(previous);dispatched=true;}
        if(full||intersects(subscribers.serial)){serial.sample(confirmed,full?undefined:changed);dispatched=true;}
        if(full||intersects(subscribers.timers)){
          if(full&&!options.eagerPeripherals)timerBridge.advance(now);
          if(timerBridge.sample(confirmed,full?undefined:changed)||full)dispatched=true;
        }
        if(full||['VCC','GND','VDDA','VREF','VBAT'].some(pin=>changed.has(pin))){analogDMA.sample(confirmed);dispatched=true;}
        if(dispatched){nativeStatus[0]=0;peripheralDue=0;}
        can?.sample(confirmed);media?.sample(confirmed);
        if(powerMode==='standby'&&(system[0x40007004]&256)&&changed.has('PA0')&&high('PA0'))wake();
      }
      let inputRevision=-1,nativeFallback=-1;
      // An instruction is atomic. Outputs after this deadline stay private until
      // the following window; GPIO reads use this window's held electrical inputs.
      while(now<deadline-1e-15){
        if(debugEnabled){
          // Pause execution at the instruction address, before interrupt entry
          // or native acceleration can run past it. The worker holds circuit
          // time between display batches while the target is stopped.
          if(debugHalted){sync(deadline);clockOrigin=now;clockCycles=0;break;}
          if(debugBreakpoints.has(cpu.r[15])&&debugSkip!==cpu.r[15]){debugHalted=true;debugReason='breakpoint';continue;}
        }
        if(adaptive){
          if(idle&&!cpu.sleeping&&now>confirmed+1e-15){deadline=now;break;}
          if(!idle&&!held&&ioRevision!==inputRevision){inputRevision=ioRevision;if(inputSensitive())deadline=Math.min(deadline,Math.max(now,confirmed+config.quantumSeconds));}
          // Resolve every published edge before executing firmware that could
          // observe it, even on a pad classified as a static resistor network.
          if(events.length&&now>confirmed+1e-15){deadline=now;break;}
        }
        if(resetRequested){restart(false,resetRequested);continue;}
        if(systemRuntime.stalls(cpu.r[15])){sync(Math.min(deadline,systemRuntime.busyUntil(),nextPeripheral()));continue;}
        let cycles=serviceInterrupt();
        if(!cycles){if(cpu.sleeping){const next=Math.min(deadline,nextPeripheral());sync(next);if(next>=deadline-1e-15)break;continue;}
          if(nativeCPU&&(f4?syscfg[0]:bootMode)===0&&!protection?.enabled()&&!(system[0xd14]&24)&&!cpu.it&&cpu.r[15]!==nativeFallback){
            // The helper checks each instruction's complete cycle cost before
            // executing it. It never crosses this hardware deadline; MMIO and
            // unsupported instructions return without partial state changes.
            const limit=Math.min(200000,Math.floor((Math.min(deadline,nextPeripheral())-now)*frequency));
            if(limit>0){const block=nativeCPU(cpu.r,flash,ram,ccm,cpu.xpsr(),limit,nativeStatus);
              if(block[0]){
                // The helper already decoded the instruction at its stopping
                // PC. Avoid calling it again merely to discover the same
                // fallback; the JS decoder executes that instruction once.
                nativeFallback=block[4]?cpu.r[15]:-1;
                cpu.setFlags(block[1]);if(block[2])cpu.exclusive=null;cpuTime(block[0]);continue;
              }}
          }
          // Native execution stops before MMIO and unhandled instructions.
          // Yield for an up-to-date electrical snapshot before the fallback.
          if(adaptive&&!held&&now>confirmed+1e-15&&!localFallback()){deadline=now;break;}
          if(debugEnabled&&(read(cpu.r[15],2)&0xff00)===0xbe00){debugHalted=true;debugReason='bkpt';continue;}
          const instructionPC=cpu.r[15],instructionIT=cpu.it;
          try{cycles=cpu.step();}catch(error){
            const candidate=error.cortexFault?.kind==='memory'?4:error.cortexFault?.kind==='bus'?5:6;
            const blocked=cpu.primask||cpu.faultmask||cpu.basepri&&priority(candidate)>=cpu.basepri
              ||cpu.ipsr&&preemptionPriority(priority(candidate))>=preemptionPriority(priority(cpu.ipsr));
            const number=protection?.record(error,blocked?0:system[0xd24]??0);if(!number)throw error;
            if(cpu.ipsr===2||cpu.ipsr===3)throw new Error('Cortex-M lockup: fault in NMI/HardFault at 0x'+instructionPC.toString(16));
            cpu.r[15]=instructionPC;cpu.it=instructionIT;activeExceptions.add(number);cpu.exception(number,system[0xd08]);cycles=12;
          }nativeFallback=-1;
          if(debugEnabled){debugSkip=-1;if(debugStep){debugStep=false;debugHalted=true;debugReason='step';}}}
        cpuTime(cycles);
      }
      if(!queued.length&&!events.length){confirmed=deadline;return adaptive?{time:deadline,events,needsInputs:true}:events;}
      const all=queued.concat(events);all.sort((a,b)=>a.time-b.time);queued=all.filter(e=>e.time>deadline+1e-15);
      confirmed=deadline;const ready=all.filter(e=>e.time<=deadline+1e-15);
      return adaptive?{time:deadline,events:ready,needsInputs:true}:ready;
    }
    reset();
    return {reset,debugCommand,immutableInputSnapshots:true,advanceTo:(time,inputs,immutable=false)=>advance(time,inputs,false,false,immutable),
      prepareWindow:(time,inputs,immutable=false)=>{const result=advance(time,inputs,true,false,immutable);return Array.isArray(result)?{time:confirmed,events:result,needsInputs:true}:result;},
      prepareIdleWindow:(time,inputs,immutable=false)=>{const result=advance(time,inputs,true,true,immutable);return Array.isArray(result)?{time:confirmed,events:result,needsInputs:true}:result;},
      // The coordinator grants this only in a memoryless circuit with all
      // other CPUs quiet, through their first wake-up or external deadline.
      // Published output edges still end the window before feedback is read.
      prepareHeldWindow:(time,inputs,immutable=false)=>advance(time,inputs,true,false,immutable,true),
      idleUntil:()=>{
        if(!active||!cpu.sleeping||queued.length||peripheralDue<=now||ioRevision!==sampledRevision)return confirmed;
        for(const number of pending)if(number<16||enabled.has(number))return confirmed;
        let time=Math.min(confirmed+.001,peripheralDue);
        if(systick.control&1)time=Math.min(time,now+((systick.value||systick.load+1)-systick.fraction)*((systick.control&4)?1:8)/frequency);
        return Math.max(confirmed,time);
      },
      nextEventTime:()=>confirmed+(config.quantumSeconds||1e-6),
      usbExchange:requests=>{if(!usb)throw new Error("STM32 USB module is missing");
        if(requests.length){peripheralDue=0;nativeStatus[0]=0;}
        if(!active){if(usbIncoming.length+requests.length>128)throw new Error("USB input queue overflow");usbIncoming.push(...requests);return [];}
        usbCompleted.sort((a,b)=>a.at-b.at);const ready=[];
        while(usbCompleted.length&&usbCompleted[0].at<=confirmed+1e-15&&ready.length<32)ready.push(usbCompleted.shift());
        return ready.concat(usb.exchange(requests,confirmed));},
      networkExchange:(frames,link)=>{if(!ethernet)throw new Error("This STM32 has no Ethernet controller");
        peripheralDue=0;nativeStatus[0]=0;
        if(!Array.isArray(frames)||frames.length>32||networkIncoming.length+frames.length>64)throw new Error("Ethernet input queue overflow");
        networkIncoming.push(...frames);networkLink=link;return ethernet.exchange([],link,confirmed);},
      presentation:()=>({usb:usb?.presentation(),ethernet:ethernet?.presentation(),can:can?.presentation(),storage:storage?.presentation?.(),media:media?.presentation?.(),power:powerMode,...(debugEnabled?{debug:{halted:debugHalted,reason:debugReason,pc:cpu.r[15]}}:{})})};
  };
})(globalThis);
