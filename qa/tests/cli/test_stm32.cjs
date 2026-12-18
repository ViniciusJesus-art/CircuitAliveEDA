/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),vm=require('node:vm');
const root=path.resolve(__dirname,'../../..'),context=vm.createContext({});
for(const name of ['mcu-serial.js','cortex-m.js','stm32-devices.js','stm32-serial.js','stm32-analog-dma.js','stm32-timers.js','stm32-system.js','stm32.js'])
  vm.runInContext(fs.readFileSync(path.join(root,'simulation/runtime',name),'utf8'),context,{filename:name});
const {CortexM}=context.CircuitAliveCortexM;
{
  const routes=context.CircuitAliveSTM32.device('stm32f427vi').routes;
  // ST names this pad PA0/WKUP; normalizing the suffix must retain its routes.
  for(const [name,role] of [['TIM2','ch1'],['TIM2','etr'],['TIM5','ch1'],['TIM8','etr'],['UART4','tx']])assert(routes[name][role].includes('PA0'));
  assert.equal(routes.SPI3.afs.PD6,5);
  assert(Object.isFrozen(routes)&&Object.isFrozen(routes.SPI3.afs));
}
function core(words) {
  const flash=new Uint8Array(4096),ram=new Uint8Array(4096),view=new DataView(flash.buffer);
  view.setUint32(0,0x20001000,true);view.setUint32(4,0x08000101,true);
  words.forEach((w,i)=>view.setUint16(0x100+i*2,w,true));
  const bus={read(address,size){const data=address>=0x20000000?ram:flash,offset=address>=0x20000000?address-0x20000000:address-0x08000000;
    assert(offset>=0&&offset+size<=data.length);let v=0;for(let i=0;i<size;i++)v|=data[offset+i]<<(8*i);return v>>>0;},
    write(address,value,size){const offset=address-0x20000000;assert(offset>=0&&offset+size<=ram.length);for(let i=0;i<size;i++)ram[offset+i]=value>>>(8*i);},
    validSP:sp=>sp>=0x20000000&&sp<=0x20001000,returned:()=>{},svc:()=>{}};
  return {cpu:new CortexM(bus),view,ram,bus};
}
{
  const {cpu}=core([0x2000,0x3801,0x3001,0x2101,0x4188]); // flags, ADC/SBC
  cpu.step();assert(cpu.z);cpu.step();assert.equal(cpu.r[0],0xffffffff);assert(!cpu.c);
  cpu.step();assert.equal(cpu.r[0],0);assert(cpu.c&&cpu.z);cpu.step();cpu.step();assert.equal(cpu.r[0],0xffffffff);
  cpu.r[0]=0x7fffffff;assert.equal(cpu.add(cpu.r[0],1),0x80000000);assert(cpu.v&&!cpu.c);
  assert.equal(cpu.shift(0x80000001,1,32),0);assert(cpu.c);
  assert.equal(cpu.shift(0x80000001,3,32),0x80000001);assert(cpu.c);
}
{
  // MOVW/MOVT, modified immediate ORR, wide ADD and UBFX.
  const {cpu}=core([0xf241,0x2034,0xf2c5,0x6078,0xf040,0x0001,0xf100,0x0101,0xf3c0,0x2207]);
  cpu.step();cpu.step();assert.equal(cpu.r[0],0x56781234);
  cpu.step();assert.equal(cpu.r[0],0x56781235);cpu.step();assert.equal(cpu.r[1],0x56781236);
  cpu.step();assert.equal(cpu.r[2],0x12);
}
{
  const {cpu}=core([0x2000,0xbf0c,0x2107,0x2109,0xb100,0x2203,0x2204]); // ITE EQ; CBZ
  for(let i=0;i<4;i++)cpu.step();assert.equal(cpu.r[1],7);assert(cpu.z);
  cpu.step();cpu.step();assert.equal(cpu.r[2],4);
}
{
  const {cpu,view}=core([0xbf00]);view.setUint32(15*4,0x08000201,true);view.setUint16(0x200,0x4770,true);
  cpu.r[0]=123;cpu.r[14]=0x08000301;cpu.it=0x08;cpu.z=true;
  cpu.exception(15,0x08000000);assert.equal(cpu.r[13],0x20000fe0);assert.equal(cpu.ipsr,15);
  cpu.r[0]=456;cpu.step();assert.equal(cpu.r[0],123);assert.equal(cpu.r[13],0x20001000);
  assert.equal(cpu.r[15],0x08000100);assert.equal(cpu.it,0x08);assert(cpu.z);
  cpu.setSpecial(9,0x20000804);cpu.setSpecial(20,2);cpu.exception(15,0x08000000);cpu.step();
  assert.equal(cpu.r[13],0x20000804);assert.equal(cpu.control&2,2);
}
assert.throws(()=>core([0xbe00]).cpu.step(),/Unsupported ARM instruction/);
assert.throws(()=>context.CircuitAliveSTM32.device('stm32f103'),/Unsupported exact/);
assert.throws(()=>context.CircuitAliveSTM32.registerDevice('invalid',{family:'stm32h7'}),/layout/);
function ihex(file) {
  const bytes=[];let base=0;
  for(const line of fs.readFileSync(file,'utf8').trim().split(/\r?\n/)){
    const b=Buffer.from(line.slice(1),'hex'),count=b[0],type=b[3],low=b.readUInt16BE(1);
    assert.equal([...b].reduce((a,v)=>a+v,0)&255,0);
    if(type===4)base=b.readUInt16BE(4)*65536;
    if(type===0)for(let i=0;i<count;i++)bytes[base+low+i-0x08000000]=b[4+i];
  }
  return Array.from(bytes,b=>b??255);
}
function run(device,firmware,quantum) {
  const d=context.createDevice({device,clockHz:8e6,firmware,pins:['VCC','GND','RESET','BOOT0','PC13','PB5','PB6','PB7','PA0'],quantumSeconds:quantum});
  const inputs=[{pin:'VCC',voltage:3.3},{pin:'GND',voltage:0},{pin:'RESET',voltage:3.3},{pin:'BOOT0',voltage:0},{pin:'PA0',voltage:3.3}];
  let time=0;const events=[];
  const until=deadline=>{while(time<deadline-1e-15){time=Math.min(deadline,time+quantum);const out=d.advanceTo(time,inputs);
    assert(out.every(e=>e.time<=time+1e-15));events.push(...out);}};
  until(.0045);
  const edges=events.filter(e=>e.pin==='PC13'&&e.drive>0);assert(edges.length>=4,device+' HAL boot and SysTick');
  assert(events.some(e=>e.pin==='PA0'&&e.drive===4),device+' electrical pull-down');
  assert(events.some(e=>e.pin==='PB5'&&e.drive===2),device+' firmware reads physical PA0');
  assert(events.filter(e=>e.pin==='PB7'&&e.drive===2).length>=2,device+' TIM2 interrupt');
  assert(Math.abs(edges.at(-1).time-edges.at(-2).time-.002)<5e-6);
  inputs[4].voltage=0;until(.007);
  assert(events.some(e=>e.pin==='PB5'&&e.drive===1&&e.time>.0045));
  assert(events.some(e=>e.pin==='PB6'&&e.drive===2&&e.time>=.0045-1e-12),device+' EXTI0 falling edge');
  inputs[2].voltage=0;until(.0071);assert(events.some(e=>e.pin==='PC13'&&e.drive===0&&e.time>=.007-1e-12));
  inputs[2].voltage=3.3;until(.008);assert(events.some(e=>e.pin==='PC13'&&e.drive===2&&e.time>.0071));
  d.reset();time=0;events.length=0;until(.0045);
  assert(events.some(e=>e.pin==='PC13'&&e.drive===2&&e.time<.0005));
  return events.filter(e=>e.pin==='PC13').map(e=>[e.drive,e.time]);
}
for(const [device,file] of [['stm32f103c8','f103-hal.hex'],['stm32f427vi','f427-hal.hex']]){
  const firmware=ihex(path.join(root,'qa/data/simulation/stm32',file));
  const a=run(device,firmware,1e-6),b=run(device,firmware,5e-6);
  assert.equal(a.length,b.length);a.forEach((edge,i)=>{assert.equal(edge[0],b[i][0]);assert(Math.abs(edge[1]-b[i][1])<1e-12);});
}
{
  // BKPSRAM must survive SYSRESETREQ. This program would reset forever if the
  // 4 KiB bank were cleared on a core reset; PB8 goes HIGH only on the next boot.
  const words=[],literals=[];
  const ldr=(reg,value)=>{literals.push({index:words.length,reg,value});words.push(0);};
  ldr(0,0x40023830);ldr(1,0x40002);words.push(0x6001);ldr(0,0x40024000);
  words.push(0x6801,0x292a,0xd005,0x212a,0x6001);ldr(0,0xe000ed0c);ldr(1,0x05fa0004);words.push(0x6001,0xe7fe);
  ldr(0,0x40020400);ldr(1,0x10000);words.push(0x6001);ldr(1,0x100);words.push(0x6181,0xbf30,0xe7fe);
  const image=new Uint8Array(512),view=new DataView(image.buffer);view.setUint32(0,0x20001000,true);view.setUint32(4,0x08000101,true);
  let pool=(0x100+words.length*2+3)&~3;
  for(const literal of literals){words[literal.index]=0x4800|(literal.reg<<8)|((pool-((0x100+literal.index*2+4)&~3))>>2);view.setUint32(pool,literal.value,true);pool+=4;}
  words.forEach((word,i)=>view.setUint16(0x100+i*2,word,true));
  const device=context.createDevice({device:'stm32f427vi',clockHz:8e6,firmware:image,pins:['VCC','GND','PB8']});
  const events=device.advanceTo(20e-6,[{pin:'VCC',voltage:3.3},{pin:'GND',voltage:0}]);
  assert(events.some(e=>e.pin==='PB8'&&e.drive===2),'backup SRAM survives software reset');
}
console.log('STM32: Thumb/Thumb-2, exceptions, HAL boot/clocks, GPIO, SysTick, input windows and reset passed');
