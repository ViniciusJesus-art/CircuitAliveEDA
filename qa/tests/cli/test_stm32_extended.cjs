/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),vm=require('node:vm');
const root=path.resolve(__dirname,'../../..'),ctx=vm.createContext({});
for(const file of ['stm32-can.js','stm32-storage.js','stm32-media.js','stm32-protection.js'])vm.runInContext(fs.readFileSync(path.join(root,'simulation/runtime',file),'utf8'),ctx,{filename:file});
function fixture(options={}){
  let time=0;const memory=new Uint8Array(1024*1024),inputs=new Map(),drives=new Map(),irqs=[],dma=[],disabled=new Set();
  const env={f4:true,options,now:()=>time,frequency:()=>8e6,audioFrequency:()=>8e6,enabled:(b,n)=>!disabled.has(b+':'+n),
    irq:n=>irqs.push(n),dma:(n,d)=>dma.push(n+'_'+d),read:(n,r)=>inputs.get(n+':'+r)??drives.get(n+':'+r)!==1,
    drive:(n,r,v)=>drives.set(n+':'+r,v),readMemory(a,n){assert(a>=0x20000000&&a+n<=0x20100000);let v=0;for(let i=0;i<n;i++)v|=memory[a-0x20000000+i]<<(i*8);return v>>>0;},
    writeMemory(a,v,n){assert(a>=0x20000000&&a+n<=0x20100000);for(let i=0;i<n;i++)memory[a-0x20000000+i]=(v>>>(i*8))&255;}};
  return {env,memory,inputs,drives,irqs,dma,disabled,time:()=>time,set:t=>time=t,tick:(module,dt=1e-6)=>{time+=dt;module.advance?.(time);}};
}
function bus(module){return {read:a=>module.read(a).value,write:(a,v)=>assert(module.write(a,v>>>0,0xffffffff))};}
for(const extended of [false,true]){
  const f=fixture(),can=ctx.createSTM32CAN(f.env),{read,write}=bus(can),base=0x40006400;
  write(base,1);write(base+28,0x40000000);write(base+0x20c,1);write(base+0x21c,1);write(base+0x200,14<<8);write(base+20,0x7f);write(base,0);
  write(base+0x184,8);write(base+0x188,0x44332211);write(base+0x18c,0x88776655);
  const id=extended?(0x1234567<<3)|4:0x123<<21;write(base+0x180,id|1);
  f.tick(can,.001);assert(read(base+8)&2);assert.equal(read(base+12)&3,1);assert.equal(read(base+0x1b0),id>>>0);assert.equal(read(base+0x1b8),0x44332211);
  assert.equal(read(base+0x1bc),0x88776655);assert(f.irqs.includes(35)&&f.irqs.includes(36));write(base+12,32);assert.equal(read(base+12)&3,0);
  write(base+8,1);assert.equal(read(base+8)&15,0);
}
{
  const f=fixture(),peers=[fixture(),fixture()],modules=[];
  for(let i=0;i<2;i++){
    peers[i].env.now=f.env.now;peers[i].env.read=()=>peers.every(p=>p.drives.get('CAN1:tx')!==1);
    const can=ctx.createSTM32CAN(peers[i].env),{write}=bus(can);modules.push(can);
    write(0x40006400,1);write(0x4000641c,3);write(0x4000660c,1);write(0x4000661c,1);write(0x40006600,14<<8);write(0x40006400,0);
  }
  const a=bus(modules[0]),b=bus(modules[1]);a.write(0x40006584,2);a.write(0x40006588,0x1234);a.write(0x40006580,(0x42<<21)|1);
  for(let i=0;i<100000&&!(a.read(0x40006408)&1);i++){f.set(f.time()+.05e-6);modules.forEach(m=>m.sample(f.time()));modules.forEach(m=>m.advance(f.time()));}
  assert(a.read(0x40006408)&2,'external CAN peer must supply ACK');
  for(let i=0;i<100;i++){f.set(f.time()+.05e-6);modules.forEach(m=>m.sample(f.time()));modules.forEach(m=>m.advance(f.time()));}
  assert.equal(b.read(0x4000640c)&3,1);assert.equal(b.read(0x400065b8)&65535,0x1234);assert.equal(a.read(0x4000640c)&3,0,'normal CAN must not receive its own transmission');
}
console.log('STM32 bxCAN: standard/extended loopback, electrical peer ACK/data, FIFO, IRQ and W1C passed');
{
  const f=fixture({sdioCard:{blocks:4096},externalMemory:[{type:'sram',bank:1,bytes:65536},{type:'sdram',bank:1,bytes:65536}]}),storage=ctx.createSTM32Storage(f.env),{read,write}=bus(storage),base=0x40012c00;
  write(0xa0000000,0x1001);storage.memory(0x60000000,4,0x12345678);assert.equal(storage.memory(0x60000000,4).value,0x12345678);
  assert.throws(()=>storage.memory(0xc0000000,4),/uninitialized/);write(0xa0000140,0xd0);write(0xa0000150,16|4);storage.memory(0xc0000000,4,0x87654321);assert.equal(storage.memory(0xc0000000,4).value,0x87654321);
  write(0xa0000150,16|5);assert.throws(()=>storage.memory(0xc0000000,4),/low-power/);write(0xa0000150,16);assert.equal(storage.memory(0xc0000000,4).value,0x87654321);
  write(base,3);write(base+4,0x100);const cmd=(n,arg=0)=>{write(base+56,0x7ff);write(base+8,arg);write(base+12,0x440|n);f.tick(storage,10e-6);assert(read(base+52)&64);return read(base+20);};
  cmd(0);assert.equal(cmd(8,0x1aa),0x1aa);cmd(55);assert(cmd(41,0x40ff8000)&0x80000000);cmd(2);const rca=cmd(3)&0xffff0000;cmd(7,rca);
  write(base+36,1000000);write(base+40,512);cmd(24,2);write(base+44,0x91);
  let sent=0;for(let i=0;i<2000&&(sent<128||!(read(base+52)&256));i++){
    while(sent<128&&(read(base+72)<32)){write(base+128,0x11223300+(sent++));}f.tick(storage,.5e-6);
  }assert.equal(sent,128);assert(read(base+52)&256);assert.equal(read(base+52)&0x38,0);
  write(base+40,512);write(base+44,0x93);cmd(17,2);const result=[];
  for(let i=0;i<2000&&(result.length<128);i++){while(read(base+72))result.push(read(base+128));f.tick(storage,.5e-6);}
  assert.equal(result.length,128);assert.equal(result[0],0x11223300);assert.equal(result[127],0x1122337f);
  const absent=fixture(),empty=ctx.createSTM32Storage(absent.env),eb=bus(empty);eb.write(base,3);eb.write(base+4,256);eb.write(base+12,0x448);absent.tick(empty,100e-6);assert(eb.read(base+52)&4,'absent card must time out');
}
console.log('STM32 SDIO/FMC: card initialization, block write/read, absent-card timeout and SRAM/SDRAM retention passed');
{
  const f=fixture(),media=ctx.createSTM32Media(f.env),{read,write}=bus(media),base=0x4002b000;
  write(base+0x34,2);write(base+0x38,0xf800);write(base+0x3c,0x20000100);write(base+0x44,(3<<16)|2);write(base,0x30001|0x200);f.tick(media,.001);
  assert(read(base+4)&2);assert(f.irqs.includes(106));assert.deepEqual(Array.from(f.memory.slice(0x100,0x10c)),[0,248,0,248,0,248,0,248,0,248,0,248]);
  write(base+8,63);write(base+0x1c,2);write(base+0x34,0);write(base+0xc,0x20000100);write(base+0x3c,0x20000200);write(base+0x44,(3<<16)|2);write(base,0x10001);f.tick(media,.001);
  assert(read(base+4)&2);assert.deepEqual(Array.from(f.memory.slice(0x200,0x204)),[0,0,255,255]);
  const dcmi=0x50050000;write(dcmi+12,31);write(dcmi,0x4003);f.inputs.set('DCMI:vsync',false);f.inputs.set('DCMI:hsync',true);
  for(let value=1;value<=4;value++){for(let bit=0;bit<8;bit++)f.inputs.set('DCMI:d'+bit,!!(value&(1<<bit)));f.inputs.set('DCMI:pclk',false);media.sample();f.inputs.set('DCMI:pclk',true);media.sample();}
  assert.equal(read(dcmi+40),0x04030201);assert(f.dma.includes('DCMI_rx'));f.inputs.set('DCMI:vsync',true);media.sample();assert(read(dcmi+8)&1);assert.equal(read(dcmi)&1,0);assert(f.irqs.includes(94));
}
console.log('STM32 DMA2D/DCMI: fill, RGB565 conversion, memory output, pixel packing, snapshot, DMA and interrupts passed');
{
  const a=fixture(),b=fixture(),tx=ctx.createSTM32Media(a.env),rx=ctx.createSTM32Media(b.env),tb=bus(tx),rb=bus(rx),base=0x40015804;
  b.env.read=(name,role)=>a.drives.get(name+':'+role)===2;
  for(const [m,n] of [[tb,0],[rb,3]]){m.write(base+8,15);m.write(base+12,0x30000|0x100);m.write(base,(2<<5)|n);}
  tb.write(base+28,0xa5);tb.write(base+28,0x69);rb.write(base,(2<<5)|3|0x10000);tb.write(base,(2<<5)|0x10000);
  for(let i=0;i<200000&&rx.units[0].fifo.length<2;i++){a.set(a.time()+.01e-6);b.set(a.time());tx.advance(a.time());rx.sample();}
  assert.equal(rb.read(base+28),0xa5);assert.equal(rb.read(base+28),0x69);
}
console.log('STM32 SAI: electrical master-TX/slave-RX frames, slots and FIFO data passed');
{
  const p=ctx.createSTM32Protection({f4:true}),{read,write}=bus(p);assert.equal(read(0xe000ed90),2048);
  write(0xe000ed9c,0x20000010);write(0xe000eda0,0x1300000f);write(0xe000ed94,1);
  p.check(0x20000000,4,true,false,true,0);p.check(0x20000000,4,true,false,false,0);
  assert.throws(()=>p.check(0x20000000,2,false,true,true,0),/memory/);assert.throws(()=>p.check(0x20000100,4,false,false,true,0),/memory/);
  try{p.check(0x20000200,4,true,false,false,0);}catch(error){assert.equal(p.record(error,1<<16),4);assert.equal(read(0xe000ed34),0x20000200);assert(read(0xe000ed28)&0x82);}
  write(0xe000ed28,255);assert.equal(read(0xe000ed28),0);write(0xe000ed94,5);p.check(0x08000000,2,false,true,true,0);
}
console.log('STM32 MPU: privilege, execute-never, region bounds, background map and MemManage status passed');
// Exercise the controllers through real, unmodified ST HAL drivers and the
// complete CPU/NVIC/MMIO adapter, including an actual fault handler and WFI.
{
  const full=vm.createContext({});
  const model=JSON.parse(fs.readFileSync(path.join(root,'simulation/models/mcu_stm32f427vitx.casim'),'utf8'));
  for(const file of model.runtime.modules)vm.runInContext(fs.readFileSync(path.join(root,'simulation/models',file),'utf8'),full,{filename:file});
  const image=new Uint8Array(65536);image.fill(255);let base=0,last=0;
  for(const line of fs.readFileSync(path.join(root,'qa/data/simulation/stm32/f427-expanded.hex'),'utf8').trim().split(/\r?\n/)){
    const record=Buffer.from(line.slice(1),'hex'),count=record[0];assert.equal(record.length,count+5);assert.equal(record.reduce((a,b)=>a+b,0)&255,0);
    if(record[3]===4)base=record.readUInt16BE(4)*65536;
    if(record[3]!==0)continue;const address=base+record.readUInt16BE(1)-0x08000000;
    assert(address>=0&&address+count<=image.length);image.set(record.subarray(4,4+count),address);last=Math.max(last,address+count);
  }
  const d=full.createDevice({device:'stm32f427vi',clockHz:8e6,firmware:Array.from(image.subarray(0,last)),
    pins:['VCC','GND','PA0','PB5','PB6','PB7','PC13'],options:{gdbEnabled:1}});
  const inputs=[{pin:'VCC',voltage:3.3},{pin:'GND',voltage:0},{pin:'PA0',voltage:0}];let time=0;
  const command=(operation,rest={})=>{const r=d.debugCommand({operation,...rest});assert(!r.error,r.error);return r;};
  const inspect=()=>{command('halt');const data=Buffer.from(command('readMemory',{address:0x20001000,size:20}).data),words=[0,4,8,12,16].map(o=>data.readUInt32LE(o));command('continue');return words;};
  d.advanceTo(0,inputs);command('continue');
  while(time<.005&&d.presentation().power!=='stop')d.advanceTo(time+=.0001,inputs);
  assert.equal(d.presentation().power,'stop','HAL firmware must reach STOP');
  const before=inspect();assert.equal(before[0],0xca043201);assert.equal(before[1],0xf800);assert(before[2]&0x82);assert.equal(before[3],0);
  d.advanceTo(time+=.01,inputs);assert.deepEqual(inspect(),before,'STOP must retain memory and suspend CPU');
  inputs[2].voltage=3.3;d.advanceTo(time+=.0001,inputs);
  assert.equal(d.presentation().power,'run');assert.equal(inspect()[3],0x600dcafe,'EXTI must wake STOP and return from HAL WFI');
  inputs[2].voltage=0;d.advanceTo(time+=.0001,inputs);assert.equal(d.presentation().power,'standby');
  d.advanceTo(time+=.01,inputs);assert.equal(d.presentation().power,'standby');
  inputs[2].voltage=3.3;d.advanceTo(time+=.001,inputs);
  const resumed=inspect();assert.deepEqual(resumed.slice(0,4),[0,0,0,0],'standby must lose ordinary SRAM');
  assert.equal(resumed[4],0x5bf00001,'WKUP must reset and expose SBF to HAL');
}
console.log('STM32 real ST HAL: CAN, DMA2D, MPU fault handler, STOP retention, EXTI wake and STANDBY/WKUP reset passed');
