/* Two real HAL firmwares connected through sampled electrical pads.
 * SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),vm=require('node:vm');
const root=path.resolve(__dirname,'../../..'),devices=[],states=[new Map(),new Map()],events=[];
function image(file){const bytes=[];let base=0;for(const line of fs.readFileSync(file,'utf8').trim().split(/\r?\n/)){
  const b=Buffer.from(line.slice(1),'hex');assert.equal([...b].reduce((s,v)=>s+v,0)&255,0);if(b[3]===4)base=b.readUInt16BE(4)*65536;
  if(b[3]===0)for(let i=0;i<b[0];i++)bytes[base+b.readUInt16BE(1)+i-0x08000000]=b[4+i];}return Array.from(bytes,v=>v??255);}
for(const [index,name,firmware] of [[0,'mcu_stm32f103c8tx','f103-io.hex'],[1,'mcu_stm32f427vitx','f427-io.hex']]){
  const modelFile=path.join(root,'simulation/models',name+'.casim'),model=JSON.parse(fs.readFileSync(modelFile,'utf8')),context=vm.createContext({});
  for(const module of model.runtime.modules)vm.runInContext(fs.readFileSync(path.resolve(path.dirname(modelFile),module),'utf8'),context,{filename:module});
  const pins=model.runtime.pins.map(p=>p.id);
  devices.push({pins,backend:context.createDevice({device:model.runtime.device,clockHz:8e6,pins,quantumSeconds:.5e-6,
    firmware:image(path.join(root,'qa/data/simulation/stm32',firmware))})});
}
function voltage(outputs){let current=0,g=1e-12;for(const drive of outputs){const conductance=drive===1||drive===2?1/25:drive===3||drive===4?1/30000:0;
  g+=conductance;if(drive===2||drive===3)current+=3.3*conductance;}return current/g;}
function input(index,pin){if(['VCC','VDDA','VREF','VBAT','RESET'].includes(pin))return 3.3;if(pin==='PA0')return 1.65;if(pin==='PA1')return .825;
  if(pin==='PA10')return voltage([states[1-index].get('PA9')]);
  if(['PA4','PA5','PA6','PA7'].includes(pin))return voltage([states[0].get(pin),states[1].get(pin)]);
  return voltage([states[index].get(pin)]);}
for(let step=1;step<=18000;step++){
  const time=step*.5e-6,snapshots=devices.map((d,i)=>d.pins.map(pin=>({pin,voltage:input(i,pin)})));
  devices.forEach((d,index)=>{for(const e of d.backend.advanceTo(time,snapshots[index])){states[index].set(e.pin,e.drive);events.push({...e,index});}});
}
for(let index=0;index<2;index++){
  assert.equal(states[index].get('PB8'),2,'HAL UART exchange on MCU '+index);
  assert.equal(states[index].get('PB9'),2,'HAL SPI exchange on MCU '+index);
  assert.equal(states[index].get('PB10'),2,'HAL ADC scan through DMA/IRQ on MCU '+index);
  const edges=events.filter(e=>e.index===index&&e.pin==='PA8'&&(e.drive===1||e.drive===2));
  assert(edges.length>=4,'HAL PWM start');const last=edges.slice(-3);
  assert(Math.abs(last[2].time-last[0].time-.001)<1e-9,'PWM 1 kHz');
}
assert.equal(states[1].get('PB11'),2,'F427 hard-float firmware and FPU interrupt context');
console.log('STM32 real HAL: F103/F427 UART+SPI peer exchange, ADC scan/DMA/IRQ, 1 kHz PWM and F427 hard-float passed');
