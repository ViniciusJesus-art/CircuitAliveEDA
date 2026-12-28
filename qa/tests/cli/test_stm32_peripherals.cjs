/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),vm=require('node:vm');
const root=path.resolve(__dirname,'../../..'),ctx=vm.createContext({});
for(const file of ['mcu-serial.js','stm32-devices.js','stm32-serial.js','stm32-analog-dma.js','stm32-timers.js','stm32-system.js'])vm.runInContext(fs.readFileSync(path.join(root,'simulation/runtime',file),'utf8'),ctx,{filename:file});
{
  const seen=[],units=Array.from({length:4},(_,index)=>({next:Infinity,advance(time){seen.push(index);this.next=Infinity;if(index===0)units[2].next=time;}}));
  const schedule=ctx.CircuitAliveSTM32.deadlines(units);
  assert.equal(schedule.next(),Infinity);units[0].next=2;units[1].next=4;
  assert.equal(schedule.next(),2);units[0].next=5;assert.equal(schedule.next(),4);
  units[0].next=2;schedule.advance(2);assert.deepEqual(seen,[0,2]);assert.equal(schedule.next(),4);
  units[1].next=Infinity;assert.equal(schedule.next(),Infinity);
  units[3].next=1;assert.equal(schedule.next(),1);units[3].next=Infinity;assert.equal(schedule.next(),Infinity);
}
function pair(kind) {
  let time=0;const drives=[new Map(),new Map()],events=[],irqs=[],requests=[];
  const envs=[0,1].map(index=>({f4:true,pins:new Set(),profile:{},now:()=>time,frequency:()=>8e6,enabled:()=>true,
    irq:n=>irqs.push([index,n]),dma:(name,dir)=>requests.push([index,name,dir]),
    drive:(name,role,drive,when)=>{drives[index].set(name+':'+role,drive);events.push({index,name,role,drive,time:when});},
    read:(name,role)=>{
      const get=(side,signal)=>drives[side].get(name+':'+signal);
      if(kind==='uart')return get(1-index,role==='cts'?'rts':'tx')===2;
      if(kind==='spi'){const source=role==='miso'?1:0;return get(source,role)===2;}
      return get(0,role)!==1&&get(1,role)!==1; // external pull-ups, wired AND
    }}));
  const devices=envs.map(e=>ctx.createSTM32Serial(e));
  function tick(step=.1e-6){time+=step;devices.forEach(d=>d.sample(time));devices.forEach(d=>d.advance(time));}
  function until(test,limit=.003){const end=time+limit;while(!test()&&time<end)tick();assert(test(),'peripheral timeout at '+time);}
  const read=(i,a)=>devices[i].read(a).value,write=(i,a,v)=>devices[i].write(a,v,0xffffffff);
  return {devices,events,irqs,requests,tick,until,read,write,time:()=>time};
}
{
  const p=pair('spi'),serial=p.devices[0],spi=serial.units.find(u=>u.name==='SPI1'),base=spi.base;
  spi.r[8]=0x42;spi.rxRead=true;
  assert.equal(p.read(0,base+8),0x42,'first SR read observes and clears the armed overrun');
  assert.equal(serial.repeatableRead(base+8),2,'a cached repeat observes the post-clear status');
  assert.equal(p.read(0,base+8),2);assert(spi.overrunRead,'SR/CR sequence stays armed');
  assert.equal(serial.repeatableRead(base+12),null,'FIFO/data reads cannot be cached');
  assert.equal(serial.repeatableRead(0x40005414),null,'I2C event registers retain their real read sequences');
}
for(const [nine,parity,odd,stops,value] of [[false,false,false,0,0xa5],[true,false,false,2,0x1a5],[false,true,false,0,0x65],[true,true,true,2,0xa5]]) {
  const p=pair('uart'),base=0x40011000,cr=0x200c|(nine?0x1000:0)|(parity?0x400:0)|(odd?0x200:0);
  for(let i=0;i<2;i++){p.write(i,base+8,80);p.write(i,base+16,stops<<12);p.write(i,base+12,cr);}
  p.write(0,base+4,value);p.until(()=>p.read(1,base)&0x20);
  assert.equal(p.read(1,base)&15,0);assert.equal(p.read(1,base+4),value);
  p.until(()=>p.read(0,base)&64);
  p.until(()=>p.read(1,base)&16);p.read(1,base);p.read(1,base+4);assert.equal(p.read(1,base)&16,0,'SR/DR clears IDLE');
  const edges=p.events.filter(e=>e.index===0&&e.name==='USART1');assert(edges.some(e=>e.drive===1));
}
{
  const p=pair('uart'),base=0x40011000;
  for(let i=0;i<2;i++){p.write(i,base+8,80);p.write(i,base+20,0x700);p.write(i,base+12,0x200c);}
  p.write(0,base+4,0xa5);p.until(()=>p.read(1,base)&32);
  p.write(0,base+4,0x69);for(let i=0;i<2000;i++)p.tick();
  assert.equal(p.devices[0].units.find(u=>u.name==='USART1').holding,0x69,'CTS blocks the next frame');
  assert.equal(p.read(1,base+4),0xa5);p.until(()=>p.read(1,base)&32);assert.equal(p.read(1,base+4),0x69);
  assert(p.read(0,base)&512);assert(p.irqs.some(([i,n])=>i===0&&n===53),'CTS edge interrupt');
  p.write(0,base,~512);assert.equal(p.read(0,base)&512,0);
}
for(const mode of [0,1,2,3])for(const bits of [8,16])for(const lsb of [false,true])for(const softwareNSS of [false,true]){
  const p=pair('spi'),base=0x40013000,format=(mode&1)|((mode&2)?2:0)|(bits===16?0x800:0)|(lsb?128:0);
  if(!softwareNSS)p.write(0,base+4,4);
  p.write(0,base,(softwareNSS?0x344:0x44)|format);p.write(1,base,(softwareNSS?0x240:0x40)|format);
  const a=bits===16?0xa53c:0xa5,b=bits===16?0x69b2:0x69;
  p.write(1,base+12,b);p.tick();p.write(0,base+12,a);
  p.until(()=>!!(p.read(0,base+8)&1)&&!!(p.read(1,base+8)&1));
  assert.equal(p.read(0,base+12),b,'SPI controller mode '+mode);assert.equal(p.read(1,base+12),a,'SPI target mode '+mode);
  if(!softwareNSS){p.write(0,base,4|format);p.tick();assert(p.events.some(e=>e.index===0&&e.role==='nss'&&e.drive===2),'hardware NSS releases after SPE');}
}
{
  const p=pair('i2c'),base=0x40005400;
  for(let i=0;i<2;i++){p.write(i,base+4,8);p.write(i,base+28,40);p.write(i,base,0x401);}
  p.write(1,base+8,0x4084); // target address 42h
  p.write(0,base,0x501);p.until(()=>p.read(0,base+20)&1);
  p.write(0,base+16,0x84);p.until(()=>p.read(1,base+20)&2);
  p.read(1,base+20);p.read(1,base+24);p.until(()=>p.read(0,base+20)&2);
  p.read(0,base+20);p.read(0,base+24);p.write(0,base+16,0xa5);
  p.until(()=>p.read(1,base+20)&64);assert.equal(p.read(1,base+16),0xa5);
  p.until(()=>p.read(0,base+20)&4);p.write(0,base,0x601);
  p.until(()=>!(p.read(0,base+24)&2));
  p.read(1,base+20);p.write(1,base,0x401); // clear STOPF
  // Unmatched address must NACK; a peer response is never fabricated.
  p.write(0,base,0x501);p.until(()=>p.read(0,base+20)&1);p.write(0,base+16,0x86);
  p.until(()=>p.read(0,base+20)&0x400);
}
{
  const p=pair('i2c'),base=0x40005400;
  for(let i=0;i<2;i++){p.write(i,base+4,8);p.write(i,base+28,40);p.write(i,base,0x401);}
  p.write(1,base+8,0x4084);
  p.write(0,base,0x501);p.until(()=>p.read(0,base+20)&1);p.write(0,base+16,0x84);
  p.until(()=>p.read(1,base+20)&2);p.read(1,base+20);p.read(1,base+24);
  p.until(()=>p.read(0,base+20)&2);p.read(0,base+20);p.read(0,base+24);p.write(0,base+16,0x10);
  p.until(()=>p.read(1,base+20)&64);assert.equal(p.read(1,base+16),0x10);p.until(()=>p.read(0,base+20)&4);
  p.write(0,base,0x501);p.until(()=>p.read(0,base+20)&1);p.write(0,base+16,0x85);
  p.until(()=>p.read(1,base+20)&2);p.read(1,base+20);p.read(1,base+24);p.write(1,base+16,0x5a);
  p.until(()=>p.read(0,base+20)&2);p.write(0,base,1);p.read(0,base+20);p.read(0,base+24);p.write(0,base,0x201);
  p.until(()=>p.read(0,base+20)&64);assert.equal(p.read(0,base+16),0x5a);
  p.until(()=>!(p.read(0,base+24)&2));assert(p.read(1,base+20)&0x400,'target observes controller NACK');
}
console.log('STM32 peripherals: USART framing/IDLE, SPI 8/16-bit all modes/orders/NSS, I2C repeated START/read/ACK/NACK/STOP passed');
function mixed(f4=true) {
  let time=0,analog,timers;const memory=new Uint8Array(4096),view=new DataView(memory.buffer),inputs=new Map(),events=[],irqs=[],analogEvents=[];
  const env={f4,profile:{},pins:new Set(),now:()=>time,frequency:()=>8e6,adcFrequency:()=>2e6,referenceVoltage:()=>3.3,enabled:()=>true,
    voltage:pin=>inputs.get(pin)??0,read:(name,role)=>inputs.get(name+':'+role)??false,irq:n=>irqs.push(n),
    drive:(name,role,drive,when)=>events.push({name,role,drive,time:when}),dma:(name,dir)=>analog.request(name,dir),trigger:(name,when)=>analog.trigger(name,when),
    dac:(pin,level,when)=>analogEvents.push({pin,level,time:when}),
    readMemory(address,size){if(address>=0x20000000&&address+size<=0x20001000){const offset=address-0x20000000;return size===1?view.getUint8(offset):size===2?view.getUint16(offset,true):view.getUint32(offset,true);}
      const result=analog.read((address&~3)>>>0);if(result)return result.value>>>((address&3)*8);throw new Error('Bus fault');},
    writeMemory(address,value,size){if(address>=0x20000000&&address+size<=0x20001000){const offset=address-0x20000000;if(size===1)view.setUint8(offset,value);else if(size===2)view.setUint16(offset,value,true);else view.setUint32(offset,value,true);return;}
      if(analog.write(address,value,(2**(size*8)-1)>>>0))return;throw new Error('Bus fault');}};
  analog=ctx.createSTM32AnalogDMA(env);timers=ctx.createSTM32Timers(env);
  function at(next){time=next;timers.advance(time);analog.advance(time);}
  return {analog,timers,env,at,inputs,events,irqs,analogEvents,memory,view,time:()=>time,
    read:a=>analog.read(a)?.value??timers.read(a)?.value,
    write:(a,v)=>{if(!analog.write(a,v,0xffffffff))assert(timers.write(a,v,0xffffffff));}};
}
for(const f4 of [false,true]){
  const p=mixed(f4),adc=f4?0x40012000:0x40012400;
  p.inputs.set('PA0',1.65);p.inputs.set('PA1',3.3);
  p.write(adc+8,1|(f4?0x40000000:0x400000));p.at(20e-6);
  assert(p.read(adc)&2);assert.equal(p.read(adc+76),2048);assert.equal(p.read(adc)&2,0);
  // Two-channel regular sequence goes through the correct DMA request mapping.
  const dma=f4?0x40026410:0x40020008;
  p.write(dma+4,2);p.write(dma+8,adc+76);p.write(dma+12,0x20000000);
  p.write(dma,f4?0x2c11:0x583);
  p.write(adc+4,0x100);p.write(adc+44,1<<20);p.write(adc+52,1<<5);
  p.write(adc+8,1|(f4?0x40000100:0x400100));p.at(50e-6);
  assert.equal(p.view.getUint16(0,true),2048);assert.equal(p.view.getUint16(2,true),4095);
  assert.equal(p.read(dma+4),0);assert.equal(p.read(dma)&1,0);assert(p.irqs.includes(f4?72:27));
  // Injected sequence and threshold watchdog use separate result/status registers.
  p.write(adc+4,0x400040);p.write(adc+36,1000);p.write(adc+56,0);
  p.write(adc+8,1|(f4?0x400000:0x200000));p.at(80e-6);
  assert(p.read(adc)&4);assert(p.read(adc)&1);assert.equal(p.read(adc+60),2048);
  p.analog.reset('apb2',1<<(f4?8:9));assert.equal(p.read(adc+8),0);assert.equal(p.read(adc+76),0);
  if(f4){p.analog.reset('ahb',1<<22);assert.equal(p.read(dma),0);assert.equal(p.read(0x40026400),0);}
}
{
  const p=mixed(),dma=0x40026410;
  p.view.setUint32(0x100,0x12345678,true);p.view.setUint32(0x104,0xa5a56969,true);
  p.write(dma+4,2);p.write(dma+8,0x20000100);p.write(dma+12,0x20000200);p.write(dma,0x5681); // M2M, words, increment both
  p.at(10e-6);assert.equal(p.view.getUint32(0x200,true),0x12345678);assert.equal(p.view.getUint32(0x204,true),0xa5a56969);
  assert(p.read(0x40026400)&32);
  p.write(0x40026408,63);assert.equal(p.read(0x40026400),0);
  p.write(dma+4,1);p.write(dma+8,0x10000000);p.write(dma,0x4081);p.at(20e-6);
  assert(p.read(0x40026400)&8);assert.equal(p.read(dma)&1,0); // transfer error, no invented CCM access
}
{
  const p=mixed(),tim=0x40000000;
  for(const [off,value] of [[40,7],[44,99],[52,25],[24,0x68],[32,1],[20,1],[16,0],[0,1]])p.write(tim+off,value);
  p.at(300e-6);const edges=p.events.filter(e=>e.name==='TIM2'&&e.role==='ch1');
  assert(edges.some(e=>e.drive===1&&Math.abs(e.time-25e-6)<1e-12));
  assert(edges.some(e=>e.drive===2&&Math.abs(e.time-100e-6)<1e-12));
  // Counter direction and preloaded ARR/CCR apply on update, rather than write.
  p.write(tim+0,0x81);p.write(tim+44,49);p.write(tim+52,10);p.at(350e-6);
  assert.equal(p.timers.units.find(u=>u.name==='TIM2').arr,99);p.at(400e-6);
  assert.equal(p.timers.units.find(u=>u.name==='TIM2').arr,49);
}
{
  const p=mixed(),tim=0x40000400;
  for(const [off,v] of [[40,7],[44,10],[52,5],[24,0x60],[32,1],[20,1],[0,0x21]])p.write(tim+off,v);
  p.at(45e-6);const edges=p.events.filter(e=>e.name==='TIM3'&&e.role==='ch1'&&e.drive===1);
  assert(edges.some(e=>Math.abs(e.time-5e-6)<1e-12));assert(edges.some(e=>Math.abs(e.time-25e-6)<1e-12));
}
{
  const p=mixed(),tim=0x40000000;
  for(const [off,v] of [[40,7],[44,9],[52,5],[24,0x30],[32,1],[20,1],[0,1]])p.write(tim+off,v);
  p.at(26e-6);
  assert.deepEqual(p.events.filter(e=>e.name==='TIM2'&&e.role==='ch1'&&e.time>0).map(e=>e.drive),[2,1,2]);
  // No counter/reference change: configuration must still republish the pad.
  p.write(tim+32,3);assert.equal(p.events.at(-1).drive,1);
  p.write(tim+32,0);assert.equal(p.events.at(-1).drive,0);
  p.write(tim+32,1);assert.equal(p.events.at(-1).drive,2);
}
{
  const p=mixed(),tim=0x40000000;
  for(const [off,v] of [[40,7],[44,65535],[24,1],[32,1],[20,1],[16,0],[0,1]])p.write(tim+off,v);
  p.at(12e-6);p.inputs.set('TIM2:ch1',true);p.timers.sample(p.time());
  assert(p.read(tim+16)&2);assert.equal(p.read(tim+52),12);assert.equal(p.read(tim+16)&2,0);
}
{
  const p=mixed(),tim=0x40010000;
  for(const [off,v] of [[44,79],[52,40],[24,0x60],[32,5],[68,0xb004],[20,1],[0,1]])p.write(tim+off,v);
  p.at(5.25e-6);p.inputs.set('TIM1:bkin',true);p.timers.sample(p.time());p.at(8e-6);
  assert.equal(p.read(tim+68)&0x8000,0);assert(p.read(tim+16)&128);
  const state={ch1:0,ch1n:0};
  for(const e of p.events.filter(e=>e.name==='TIM1'&&['ch1','ch1n'].includes(e.role)).sort((a,b)=>a.time-b.time)){
    state[e.role]=e.drive;assert(!(state.ch1===2&&state.ch1n===2),'complementary outputs overlap');
    if(e.time>5.25e-6)assert.notEqual(e.drive,2,'break cancels pending dead-time turn-on');
  }
}
console.log('STM32 peripherals: ADC sequences/injected/watchdog, DMA transfers/errors, PWM/preload/center/capture/dead-time/break passed');
for(const f4 of [false,true]){
  let time=0;const flash=new Uint8Array(131072);flash.fill(255);const resets=[],irqs=[];
  const env={f4,profile:{flashControl:f4?0x40023c00:0x40022000},options:{},now:()=>time,flashData:()=>flash,
    enabled:()=>true,powered:()=>true,frequency:()=>8e6,voltage:()=>3.3,hseHz:8e6,rcc:()=>0x8103,backupWritable:()=>true,
    reset:reason=>resets.push(reason),irq:n=>irqs.push(n),exti:n=>irqs.push('EXTI'+n)};
  const system=ctx.createSTM32System(env),base=env.profile.flashControl;
  const write=(a,v)=>assert(system.write(a,v,0xffffffff)),read=a=>system.read(a).value;
  system.program(0x08001000,0x1234,2);assert.equal(flash[0x1000],255);assert(read(base+12)&16);
  write(base+12,0xffffffff);write(base+4,0x45670123);write(base+4,0xcdef89ab);write(base+16,f4?0x101:1);
  system.program(0x08001000,0x1234,2);assert(read(base+12)&(f4?65536:1));time=50e-6;system.advance(time);
  assert.equal(flash[0x1000],0x34);assert.equal(flash[0x1001],0x12);assert(read(base+12)&(f4?1:32));
  system.program(0x08001000,0xffff,2);assert(read(base+12)&(f4?128:4));
  if(!f4)write(base+20,0x08001000);write(base+16,f4?0x10002:0x42);time=.03;system.advance(time);assert.equal(flash[0x1000],255);
  write(0x40023000,0x12345678);assert.equal(read(0x40023000),0xdf8a8a2b);write(0x40023008,1);assert.equal(read(0x40023000),0xffffffff);
  write(0x40003000,0x5555);write(0x40003004,0);write(0x40003008,3);write(0x40003000,0xcccc);
  time+=.0001;system.advance(time);write(0x40003000,0xaaaa);time+=.0005;system.advance(time);assert(resets.includes(0x20000000));
  const restarted=ctx.createSTM32System(env,system.retain()),previousResets=resets.length;
  time+=.6;restarted.advance(time);assert.equal(resets.length,previousResets+1,'IWDG remains enabled after reset');
  write(0x40002c04,0x250);write(0x40002c00,0xc2);time+=2.1*4096/8e6;system.advance(time);
  assert(read(0x40002c08)&1);assert(irqs.includes(16),'WWDG early warning');
  time+=4096/8e6;system.advance(time);assert(resets.includes(0x40000000),'WWDG reset');
  if(f4){write(0x40002824,0xca);write(0x40002824,0x53);write(0x4000280c,0x80);write(0x40002800,0x00235959);write(0x40002804,0x0020a228);
    write(0x4000280c,0);time+=1.01;system.advance(time);assert.equal(read(0x40002800),0);assert.equal(read(0x40002804)&0x1f3f,0x0229);}
  else{write(0x40002804,16);write(0x40002818,0);write(0x4000281c,123);write(0x40002804,0);time+=1.01;system.advance(time);assert.equal(read(0x4000281c),124);}
}
console.log('STM32 peripherals: Flash locking/program/erase/errors, CRC, watchdog expiry and RTC calendar/counter passed');
{
  let time=0;const flash=new Uint8Array(2097152),base=0x40023c00;
  const env={f4:true,profile:{flashControl:base},options:{},now:()=>time,flashData:()=>flash,
    enabled:()=>true,powered:()=>true,frequency:()=>8e6,voltage:()=>3.3,hseHz:8e6,rcc:()=>0,backupWritable:()=>true,reset:()=>{},irq:()=>{},exti:()=>{}};
  const system=ctx.createSTM32System(env),write=(off,v)=>system.write(base+off,v,0xffffffff);
  write(4,0x45670123);write(4,0xcdef89ab);
  write(16,0x10002|(16<<3));assert(system.stalls(0x08100000));assert(!system.stalls(0x08000000));
  time=.03;system.advance(time);assert.equal(flash[0x100000],255);assert.equal(flash[0x104000],0);assert.equal(flash[0],0);
  write(16,0x10004);assert(system.stalls(0));assert(!system.stalls(0x08100000));
  time=.06;system.advance(time);assert.equal(flash[0],255);assert.equal(flash[0x104000],0);
  flash[0]=0;write(16,0x18004);assert(system.stalls(0x08000000)&&system.stalls(0x08100000));
  time=.09;system.advance(time);assert.equal(flash[0],255);assert.equal(flash[0x104000],255);
  write(16,0x10002|(12<<3));assert(system.read(base+12).value&128,'reserved SNB encoding must fail');
}
{
  const p=mixed(),dac=0x40007400,stream=0x40026088;p.inputs.set('VCC',3.3);
  p.write(dac,1);p.write(dac+8,2048);p.at(1e-6);
  assert.equal(p.read(dac+44),2048);assert(Math.abs(p.analogEvents.at(-1).level-2048/4095)<1e-12);
  p.write(dac,0x3d);p.write(dac+12,0xfff0);p.at(2e-6);assert.equal(p.read(dac+44),2048);
  p.write(dac+4,1);p.at(3e-6);assert.equal(p.read(dac+44),4095);
  p.view.setUint32(0,1024,true);p.view.setUint32(4,3072,true);
  p.write(stream+4,2);p.write(stream+8,dac+8);p.write(stream+12,0x20000000);p.write(stream,0x0e005441);
  p.write(dac,0x3005);p.write(dac+8,2048);
  p.analog.trigger('TIM6_trgo',p.time());p.at(4e-6);assert.equal(p.read(dac+44),2048);
  p.analog.trigger('TIM6_trgo',p.time());p.at(5e-6);assert.equal(p.read(dac+44),1024);
  p.analog.trigger('TIM6_trgo',p.time());p.at(6e-6);assert.equal(p.read(dac+44),3072);
  p.analog.trigger('TIM6_trgo',p.time());assert(p.read(dac+52)&0x2000);assert(p.irqs.includes(70));
}
console.log('STM32 peripherals: DAC data alignment, output levels, software/timer triggers, DMA and underrun passed');
// New modes share the existing electrical engines; exercise the pads rather
// than injecting receive registers or fabricated acknowledgements.
{
  const p=pair('i2c'),base=0x40005400;
  for(let i=0;i<2;i++){p.write(i,base+4,8);p.write(i,base+28,40);p.write(i,base,0x401);}
  p.write(1,base+8,0xc2a5); // 10-bit address 2a5h
  p.write(0,base,0x501);p.until(()=>p.read(0,base+20)&1);p.write(0,base+16,0xf4);
  p.until(()=>p.read(0,base+20)&8);assert.equal(p.read(1,base+20)&2,0,'10-bit header alone must not assert ADDR');
  p.write(0,base+16,0xa5);p.until(()=>p.read(1,base+20)&2);
  p.read(1,base+20);p.read(1,base+24);p.until(()=>p.read(0,base+20)&2);p.read(0,base+20);p.read(0,base+24);
  p.write(0,base+16,0x42);p.until(()=>p.read(1,base+20)&64);assert.equal(p.read(1,base+16),0x42);p.until(()=>p.read(0,base+20)&4);
  p.write(0,base,0x501);p.until(()=>p.read(0,base+20)&1);p.write(0,base+16,0xf5);p.until(()=>p.read(1,base+20)&2);
  p.read(1,base+20);p.read(1,base+24);p.write(1,base+16,0x69);p.until(()=>p.read(0,base+20)&2);
  p.write(0,base,1);p.read(0,base+20);p.read(0,base+24);p.write(0,base,0x201);
  p.until(()=>p.read(0,base+20)&64);assert.equal(p.read(0,base+16),0x69);p.until(()=>!(p.read(0,base+24)&2));
}
{
  const p=pair('spi'),base=0x40013000;
  p.write(0,base,0x3344);p.write(1,base,0x3240); // CRCEN/CRCNEXT, software NSS
  p.write(1,base+12,0x69);p.tick();p.write(0,base+12,0xa5);
  p.until(()=>!!(p.read(0,base+8)&1)&&!!(p.read(1,base+8)&1));
  assert.equal(p.read(0,base+12),0x69);assert.equal(p.read(1,base+12),0xa5);
  p.until(()=>!(p.read(0,base+8)&128));assert.equal(p.read(0,base+8)&16,0);assert.equal(p.read(1,base+8)&16,0);
  assert.equal(p.read(0,base+20),p.read(1,base+24));assert.equal(p.read(1,base+20),p.read(0,base+24));
}
for(const format of [0,1,2]){
  const p=pair('spi'),base=0x40003800;
  p.write(0,base+32,4);p.write(1,base+32,4);
  p.write(0,base+28,0x800|(format<<4));p.write(1,base+28,0x800|(format<<4));
  p.write(0,base+12,0xa569);p.write(1,base+28,0xd00|(format<<4));p.write(0,base+28,0xe00|(format<<4));
  p.until(()=>p.read(1,base+8)&1);assert.equal(p.read(1,base+12),0xa569,'I2S format '+format);
}
console.log('STM32 serial extensions: 10-bit I2C repeated-START, SPI CRC and electrical I2S formats passed');
for(const f4 of [false,true]){
  let time=0,controller;const flash=new Uint8Array(131072),base=f4?0x40023c00:0x40022000;
  const env={f4,profile:{flashControl:base},options:{},now:()=>time,flashData:()=>flash,enabled:()=>true,powered:()=>true,frequency:()=>8e6,
    voltage:()=>3.3,hseHz:8e6,rcc:()=>0,backupWritable:()=>true,reset:()=>{},irq:()=>{},exti:()=>{}};
  controller=ctx.createSTM32System(env);
  const write=(off,v)=>assert(controller.write(base+off,v,0xffffffff));
  const finish=()=>{time+=.03;controller.advance(time);};
  const unlock=()=>{write(4,0x45670123);write(4,0xcdef89ab);write(8,f4?0x08192a3b:0x45670123);write(8,f4?0x4c5d6e7f:0xcdef89ab);};
  unlock();if(f4)write(20,0x0ffeaaee);else{write(16,0x210);controller.optionMemory(0x1ffff808,2,254);}finish();
  controller=ctx.createSTM32System(env,controller.retain());unlock();write(16,f4?0x201:1);controller.program(0x08000000,0,2);
  assert(controller.read(base+12).value&16,'option WRP must reject writes after reset');assert.equal(flash[0],0);
  write(12,0xffffffff);controller.program(0x08004000,0,2);finish();assert.equal(flash[0x4000],0);
  // Options persist across MCU reset; returning RDP level 1 to level 0 must
  // erase user Flash instead of exposing protected contents.
  unlock();if(f4)write(20,0x0fff55ee);else{write(16,0x210);controller.optionMemory(0x1ffff800,2,0x55);}finish();
  controller=ctx.createSTM32System(env,controller.retain());assert(controller.readProtected());unlock();
  if(f4)write(20,0x0fffaaee);else{write(16,0x210);controller.optionMemory(0x1ffff800,2,0xa5);}finish();
  assert.equal(flash[0],255);assert.equal(flash[0x4000],255);
  controller=ctx.createSTM32System(env,controller.retain());assert(!controller.readProtected());
  if(!f4)assert.equal(controller.optionMemory(0x1ffff800,2).value,0x5aa5);
}
console.log('STM32 Flash options: unlock/program, reset persistence, write protection and RDP regression erase passed');
{
  const p=pair('uart'),base=0x40011000;p.write(0,base+8,80);p.write(0,base+16,0x900);p.write(0,base+12,0x2008);p.write(0,base+4,0xa5);
  p.until(()=>p.read(0,base)&64);
  const edges=p.events.filter(e=>e.name==='USART1'&&e.role==='ck'&&e.time>0);
  assert.equal(edges.length,16,'LBCL enables one synchronous clock pulse per data bit');
  assert(edges[0].time>=10e-6,'start bit must not generate CK pulses');assert.equal(edges.at(-1).drive,1);
}
{
  const p=pair('uart'),base=0x40011000;
  for(let i=0;i<2;i++){p.write(i,base+8,80);p.write(i,base+16,0x4060);p.write(i,base+12,0x200c);}
  p.write(0,base+12,0x200d);p.until(()=>p.read(1,base)&256);assert(p.irqs.some(([i,n])=>i===1&&n===53));
  p.until(()=>p.read(0,base)&64);const edges=p.events.filter(e=>e.index===0&&e.name==='USART1'&&e.role==='tx');
  const start=edges.find(e=>e.drive===1),end=edges.find(e=>e.drive===2&&e.time>start.time);
  assert(Math.abs(end.time-start.time-130e-6)<1e-9,'LIN break must last 13 baud periods');
}
for(const f4 of [false,true]){
  const p=mixed(f4),master=f4?0x40012000:0x40012400,slave=master+(f4?0x100:0x400);
  p.inputs.set('PA0',1.65);p.inputs.set('PA1',3.3);p.write(slave+52,1);p.write(slave+8,1);
  if(f4){p.write(0x40012304,22);p.write(master+0x200+52,2);p.inputs.set('PA2',.825);p.write(master+0x200+8,1);}
  else p.write(master+4,6<<16);
  p.write(master+8,1|(f4?0x40000000:0x400000));p.at(20e-6);
  assert.equal(p.read(slave+76),4095);assert.equal(p.read(f4?0x40012308:master+76)>>>0,0x0fff0800);
  if(f4)assert.equal(p.read(master+0x200+76),1024);
}
console.log('STM32 USART/ADC extensions: synchronous CK pulses, 13-bit LIN break and dual/triple simultaneous conversion passed');
