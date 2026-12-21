/* Real ST HAL PCD firmware, standard USB requests and CDC binary echo.
 * SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
const fs=require('node:fs'),path=require('node:path'),vm=require('node:vm'),assert=require('node:assert/strict');
const root=path.resolve(__dirname,'../../..');
for(const [modelName,image] of [['mcu_stm32f103c8tx','f103-usb'],['mcu_stm32f427vitx','f427-usb']]){
  const model=JSON.parse(fs.readFileSync(path.join(root,'simulation/models',modelName+'.casim'))),context=vm.createContext({});
  for(const name of model.runtime.modules)vm.runInContext(fs.readFileSync(path.resolve(root,'simulation/models',name),'utf8'),context,{filename:name});
  const pins=model.runtime.pins.map(p=>p.id),d=context.createDevice({device:model.runtime.device,clockHz:8e6,pins,
    firmware:[...fs.readFileSync(path.join(root,'qa/data/simulation/stm32_usb',image+'.bin'))],quantumSeconds:1e-5});
  const inputs=pins.map(pin=>({pin,voltage:['VCC','GND','VDDA','VREF','VBAT','RESET'].includes(pin)&&pin!=='GND'?3.3:0}));
  let time=0,id=0;const complete=new Map();
  function exchange(requests=[]){for(const r of d.usbExchange(requests)){assert(r.at<=time+1e-15,"USB completion escaped the accepted simulation frontier");complete.set(r.id,r);}}
  function step(){time+=1e-5;d.advanceTo(time,inputs);exchange();}
  function request(type,endpoint,input,data=[],length=data.length,setup=[0,0,0,0,0,0,0,0]){
    const r={id:++id,type,endpoint,input,data:[...data],requestedLength:length,setup:[...setup],packetSize:64};exchange([r]);return r.id;
  }
  function result(id){const end=time+.3;while(!complete.has(id)&&time<end)step();assert(complete.has(id),modelName+' USB timeout '+JSON.stringify(d.presentation()));return complete.get(id);}
  function control(input,code,value,length,data=[],kind=input?0x80:0){
    const id=request(3,0,input,data,length,[kind,code,value&255,value>>>8,0,0,length&255,length>>>8]);
    const out=result(id);assert.equal(out.result,1,modelName+' USB control '+code);return [...out.data];
  }
  exchange([{id:0,type:2}]);
  const descriptor=control(true,6,0x100,18);assert.equal(descriptor.length,18);assert.equal(descriptor[1],1);
  assert.deepEqual(descriptor.slice(8,12),[9,18,1,202]);
  const configuration=control(true,6,0x200,255);assert.equal(configuration.length,67);assert.equal(configuration[4],2);
  control(false,5,7,0);assert.equal(d.presentation().usb.address,7);
  control(false,9,1,0);
  assert.deepEqual(control(true,8,0,1),[1]);
  const coding=[0x80,0x25,0,0,0,0,8];control(false,0x20,0,7,coding,0x21);
  assert.deepEqual(control(true,0x21,0,7,[],0xa1),coding);
  control(false,0x22,3,0,[],0x21);
  const payload=Array.from({length:128},(_,i)=>(i*31)&255);
  const incoming=request(5,1,true,[],128),outgoing=request(5,1,false,payload);
  assert.equal(result(outgoing).result,1);assert.deepEqual([...result(incoming).data],payload);
  const waiting=request(6,2,true,[],8);exchange([{id:waiting,type:8}]);for(let i=0;i<10;i++)step();assert(!complete.has(waiting));
  const tiny=request(5,1,true,[],1),oversized=request(5,1,false,[1,2,3,4]);
  assert.equal(result(oversized).result,1);assert.equal(result(tiny).result,2,'host buffer overflow reports a USB error without stopping firmware');
  const stall=request(3,0,true,[],1,[0xc0,0xfe,0,0,0,0,1,0]);assert.equal(result(stall).result,2);
  exchange([{id:0,type:2}]);assert.equal(control(true,6,0x100,18).length,18);
  // Past one second at 168 MHz, timestamp ULPs exceed the former fixed tick
  // rounding tolerance. SysTick/WFI must still advance and service USB.
  time=1.2;d.advanceTo(time,inputs);exchange();
  assert.equal(control(true,6,0x100,18).length,18,'USB remains responsive after a long WFI interval');
  d.reset();assert.equal(d.presentation().usb.pending,0);
  console.log(modelName+': HAL PCD enumeration, control IN/OUT, CDC multi-packet binary echo, cancel, STALL and bus reset passed');
}
