/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),vm=require('node:vm');
const root=path.resolve(__dirname,'../../..'),context=vm.createContext({});
for(const name of ['mcu-serial.js','cortex-m.js','stm32-devices.js','stm32-serial.js','stm32-analog-dma.js','stm32-timers.js','stm32-system.js','stm32-usb.js','stm32-ethernet.js','stm32-can.js','stm32-storage.js','stm32-media.js','stm32-protection.js','stm32.js'])
  vm.runInContext(fs.readFileSync(path.join(root,'simulation/runtime',name),'utf8'),context,{filename:name});
for(const device of ['stm32f103c8','stm32f427vi']) {
  const firmware=new Uint8Array(512),view=new DataView(firmware.buffer);
  view.setUint32(0,0x20001000,true);view.setUint32(4,0x08000101,true);
  [0x2001,0x3001,0x6008,0xe7fc,0xbe00].forEach((v,i)=>view.setUint16(0x100+i*2,v,true));
  const config={device,clockHz:8e6,firmware:Array.from(firmware),pins:['VCC','GND'],options:{gdbEnabled:1}};
  const d=context.createDevice(config);let time=0;
  const tick=()=>d.advanceTo(time+=1e-6,[{pin:'VCC',voltage:3.3},{pin:'GND',voltage:0}]);
  const command=(operation,rest={})=>{const result=d.debugCommand({operation,...rest});assert(!result.error,result.error);return result;};
  const regs=()=>command('registers').registers;
  tick();assert(command('status').halted);assert.equal(regs()[15],0x08000100);
  command('step');tick();assert.equal(regs()[0],1);assert.equal(regs()[15],0x08000102);
  tick();assert.equal(regs()[0],1,'halt must not execute CPU instructions');
  const values=Array.from(regs());values[1]=0x20000000;command('writeRegisters',{registers:values});
  command('breakpoint',{address:0x08000104,insert:true});command('continue');tick();
  assert.equal(command('status').reason,'breakpoint');assert.equal(regs()[0],2);assert.equal(regs()[15],0x08000104);
  assert.deepEqual(Array.from(command('readMemory',{address:0x20000000,size:4}).data),[0,0,0,0]);
  command('step');tick();assert.equal(regs()[15],0x08000106);
  assert.deepEqual(Array.from(command('readMemory',{address:0x20000000,size:4}).data),[2,0,0,0]);
  command('continue');tick();assert.equal(regs()[0],3,'continue must step over the current breakpoint once');
  assert.equal(regs()[15],0x08000104);
  const bkpt=Array.from(regs());bkpt[15]=0x08000108;command('writeRegisters',{registers:bkpt});
  command('continue');tick();assert.equal(command('status').reason,'bkpt');
  command('step');tick();assert.equal(regs()[15],0x0800010c,'resuming a BKPT must pass its instruction');
  assert(d.debugCommand({operation:'writeMemory',address:0x20004fff,data:[1,2]}).error||device.includes('427'));
  assert(d.debugCommand({operation:'readMemory',address:0xffffffff,size:2}).error);
  const before=Array.from(command('readMemory',{address:0x08000100,size:2}).data);
  command('flashErase',{address:0x08000000,size:1024});command('disconnect');
  assert.deepEqual(Array.from(command('readMemory',{address:0x08000100,size:2}).data),before,'disconnect must abort staged Flash');
  command('flashErase',{address:0x08000000,size:1024});command('flashWrite',{address:0x08000000,data:Array.from(firmware)});
  command('flashWrite',{address:0x08000100,data:[9,0x20]});command('flashDone');
  command('step');tick();assert.equal(regs()[0],9,'downloaded image must be executable');
  if(device.includes('427')) {
    const r=Array.from(regs());assert.equal(r.length,56);r[23]=0x3fc00000;r[55]=0x01000000;
    command('writeRegisters',{registers:r});assert.equal(regs()[23],0x3fc00000);assert.equal(regs()[55],0x01000000);
  }
  d.reset();time=0;tick();command('step');tick();assert.equal(regs()[0],1,'session reset must restore original firmware');
  command('breakpoint',{address:0x08000102,insert:true});command('detach');tick();
  assert(!command('status').halted,'detach must remove breakpoints and resume');
  const disabled=context.createDevice({...config,options:{}});
  assert(disabled.debugCommand({operation:'status'}).error);
}
console.log('STM32 debug: halt, single-step, breakpoint resume, memory, staged Flash, FPU and session reset passed');
function bootImage(entry,marker){
  const image=new Uint8Array(512),view=new DataView(image.buffer);view.setUint32(0,0x20001000,true);view.setUint32(4,entry|1,true);
  [0x2000|marker,0x4902,0x6008,0xbf30,0xe7fd,0xbf00].forEach((w,i)=>view.setUint16(0x100+i*2,w,true));view.setUint32(0x10c,0x20000200,true);return Array.from(image);
}
for(const device of ['stm32f103c8','stm32f427vi']){
  const f4=device.includes('427'),rom=f4?0x1fff0000:0x1ffff000;
  const inputs=[{pin:'VCC',voltage:3.3},{pin:'GND',voltage:0},{pin:'BOOT0',voltage:0},{pin:'PB2',voltage:0}];
  const d=context.createDevice({device,clockHz:8e6,firmware:bootImage(0x08000100,1),pins:inputs.map(v=>v.pin),options:{gdbEnabled:1,systemFirmware:bootImage(rom+0x100,0x7c)}});
  const cmd=(operation,rest={})=>{const r=d.debugCommand({operation,...rest});assert(!r.error,r.error);return r;};
  d.advanceTo(0,inputs);cmd('writeMemory',{address:0x20000000,data:bootImage(0x20000100,0x42)});
  inputs[2].voltage=3.3;inputs[3].voltage=3.3;d.advanceTo(1e-6,inputs);
  assert.equal(cmd('registers').registers[15],0x08000100,'BOOT pins must latch only on reset');
  cmd('reset');assert.equal(cmd('registers').registers[15],0x20000100);cmd('continue');d.advanceTo(10e-6,inputs);cmd('halt');
  assert.equal(cmd('readMemory',{address:0x20000200,size:1}).data[0],0x42);
  inputs[3].voltage=0;d.advanceTo(11e-6,inputs);cmd('reset');assert.equal(cmd('registers').registers[15],rom+0x100);
  cmd('continue');d.advanceTo(20e-6,inputs);cmd('halt');assert.equal(cmd('readMemory',{address:0x20000200,size:1}).data[0],0x7c);
  assert(d.debugCommand({operation:'writeMemory',address:rom,data:[0]}).error,'system ROM must remain immutable');
}
{
  const descriptor={family:'stm32f427',flash:1048576,sram:196608,ccm:65536};
  const d=context.createDevice({device:'stm32f427_custom_package',clockHz:8e6,firmware:bootImage(0x08000100,1),pins:['VCC','GND'],options:{gdbEnabled:1,deviceProfile:descriptor}});
  assert.equal(d.debugCommand({operation:'status'}).flashBytes,1048576,'compatible package descriptors must reuse the shared runtime');
}
console.log('STM32 boot: pin latching, SRAM execution, explicit immutable system ROM and descriptor-only compatible target passed');
