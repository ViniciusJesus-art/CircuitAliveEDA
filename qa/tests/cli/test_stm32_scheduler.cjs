/* Compare scheduled peripheral advancement with eager instruction-by-instruction
 * advancement, preserving electrical events and accepted timestamps.
 * SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
const fs=require('node:fs'),path=require('node:path'),vm=require('node:vm'),assert=require('node:assert/strict');
const root=path.resolve(__dirname,'../../..');
function hex(file){const bytes=[];let base=0;for(const line of fs.readFileSync(file,'utf8').trim().split(/\s+/)){
 const b=Buffer.from(line.slice(1),'hex'),type=b[3],address=(b[1]<<8)|b[2];
 if(type===4)base=((b[4]<<8)|b[5])*65536;
 if(type===0)for(let i=0;i<b[0];i++)bytes[base+address-0x08000000+i]=b[4+i];}
 return Array.from({length:bytes.length},(_,i)=>bytes[i]??255);}
for(const f4 of [false,true])for(const kind of (f4?['hal','io','dac']:['hal','io'])){
  if(process.env.CIRCUITALIVE_STM32_CASE&&kind!==process.env.CIRCUITALIVE_STM32_CASE)continue;
  const model=JSON.parse(fs.readFileSync(path.join(root,'simulation/models',f4?'mcu_stm32f427vitx.casim':'mcu_stm32f103c8tx.casim')));
  function create(eager){const ctx=vm.createContext({});for(const file of model.runtime.modules)vm.runInContext(fs.readFileSync(path.resolve(root,'simulation/models',file),'utf8'),ctx);
    return ctx.createDevice({device:model.runtime.device,clockHz:8e6,pins:model.runtime.pins.map(p=>p.id),
      firmware:hex(path.join(root,'qa/data/simulation/stm32',(f4?'f427':'f103')+'-'+kind+'.hex')),
      options:{eagerPeripherals:eager},quantumSeconds:1e-6});}
  const fast=create(false),reference=create(true),start=performance.now();let previous=[];
  for(let i=1;i<=8000;i++){
    const inputs=Object.freeze(['VCC','GND','VDDA','VREF','VBAT','RESET','BOOT0','PA0','PA1'].map((pin,index)=>{
      const voltage=['VCC','VDDA','VREF','VBAT','RESET'].includes(pin)?(i>6500?3.2:3.3):pin==='GND'?(i>7000?.05:0):pin==='PA0'?((i%1000)>500?1.65:0):pin==='PA1'?.825:0;
      return previous[index]?.voltage===voltage?previous[index]:Object.freeze({pin,voltage});}));previous=inputs;
    const time=i*1e-6;
    const actual=JSON.parse(JSON.stringify(fast.advanceTo(time,inputs,true))),expected=JSON.parse(JSON.stringify(reference.advanceTo(time,inputs)));
    for(const event of actual)assert.ok(event.time>=(i-1)*1e-6-1e-15&&event.time<=time+1e-15,`${kind} ${event.pin} time ${event.time} outside ${(i-1)*1e-6} .. ${time}`);
    assert.deepEqual(actual,expected,`${f4} ${kind} at ${time}`);
  }
  console.log((f4?'F427':'F103')+' '+kind+': 8000 electrical windows match eager execution ('+(performance.now()-start).toFixed(0)+' ms)');
}
