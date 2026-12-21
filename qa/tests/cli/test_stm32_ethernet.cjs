/* Real ST HAL ETH + lwIP fixture and descriptor bus/clock/queue boundaries.
 * SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
const fs=require('node:fs'),path=require('node:path'),vm=require('node:vm'),assert=require('node:assert/strict');
const root=path.resolve(__dirname,'../../..'),context=vm.createContext({}),model=JSON.parse(fs.readFileSync(path.join(root,'simulation/models/mcu_stm32f427vitx.casim')));
for(const name of model.runtime.modules)vm.runInContext(fs.readFileSync(path.resolve(root,'simulation/models',name),'utf8'),context,{filename:name});
const pins=model.runtime.pins.map(p=>p.id),device=context.createDevice({device:model.runtime.device,clockHz:8e6,pins,
  firmware:[...fs.readFileSync(path.join(root,'qa/data/simulation/stm32_ethernet/f427-ethernet.bin'))],quantumSeconds:20e-6});
const inputs=['VCC','RESET','VDDA','VREF','VBAT'].map(pin=>({pin,voltage:3.3})),frames=[];
let time=0;
function exchange(incoming=[]){for(const f of device.networkExchange(incoming,{connected:true,phyAddress:0})){
  assert(f.at<=time+1e-15,'Ethernet TX escaped accepted simulation time');frames.push([...f.bytes]);}}
function step(){time+=20e-6;device.advanceTo(time,inputs);exchange();}
function until(predicate){const end=time+.2;while(!predicate()&&time<end)step();assert(predicate(),JSON.stringify(device.presentation()));}
for(let i=0;i<3000;i++)step();
assert(device.presentation().ethernet.txDescriptor>=0x20000000,'HAL initialized DMA lists');frames.length=0;
const remote=[2,0xaa,0xbb,0xcc,0xdd,0xee],host=[10,0,2,2],guest=[10,0,2,15],mac=[2,0xca,0xfe,0,0,1];
const arp=[...Array(6).fill(255),...remote,8,6,0,1,8,0,6,4,0,1,...remote,...host,...Array(6).fill(0),...guest];
exchange([arp]);until(()=>frames.some(b=>b[12]===8&&b[13]===6&&b[21]===2));
const reply=frames.find(b=>b[12]===8&&b[13]===6&&b[21]===2);
assert.deepEqual(reply.slice(22,28),mac);assert.deepEqual(reply.slice(28,32),guest);
function sum(b,seed=0){for(let i=0;i<b.length;i+=2)seed+=(b[i]<<8)|(b[i+1]??0);while(seed>65535)seed=(seed&65535)+(seed>>>16);return seed;}
function put16(b,at,value){b[at]=value>>>8;b[at+1]=value&255;}
function ip(protocol,payload){const header=[0x45,0,0,0,0,1,0,0,64,protocol,0,0,...host,...guest];
  put16(header,2,20+payload.length);put16(header,10,(~sum(header))&65535);return [...mac,...remote,8,0,...header,...payload];}
const data=Array.from({length:257},(_,i)=>(i*31)&255),udp=[0x12,0x34,0,7,0,0,0,0,...data];
put16(udp,4,udp.length);put16(udp,6,(~sum([...host,...guest,0,17,udp.length>>>8,udp.length&255,...udp]))&65535);
frames.length=0;exchange([ip(17,udp)]);until(()=>frames.some(b=>b[23]===17));
const echoed=frames.find(b=>b[23]===17);assert.deepEqual(echoed.slice(42,42+data.length),data);
assert.equal(sum(echoed.slice(14,34)),65535,'MAC TX IPv4 checksum offload');
assert.equal(sum([...guest,...host,0,17,udp.length>>>8,udp.length&255,...echoed.slice(34,34+udp.length)]),65535,'MAC TX UDP pseudoheader checksum offload');
const ping=[8,0,0,0,0x12,0x34,0,1,...data];put16(ping,2,(~sum(ping))&65535);
frames.length=0;exchange([ip(1,ping)]);until(()=>frames.some(b=>b[23]===1&&b[34]===0));
assert.deepEqual(frames.find(b=>b[23]===1).slice(42,42+data.length),data);
assert.equal(device.presentation().ethernet.dropped,0);
// Standalone peripheral: no register/DMA side effects outside its SRAM bus.
let now=0,gated=false;const ram=new Uint8Array(4096),view=new DataView(ram.buffer),irqs=[];
const env={f4:true,profile:{sram:4096},now:()=>now,enabled:()=>!gated,irq:n=>irqs.push(n),
  readMemory:(a,n)=>n===4?view.getUint32(a-0x20000000,true):ram[a-0x20000000],
  writeMemory:(a,v,n)=>{if(n===4)view.setUint32(a-0x20000000,v,true);else ram[a-0x20000000]=v;}};
const eth=context.createSTM32Ethernet(env),base=0x40028000;
const write=(o,v)=>eth.write(base+o,v,0xffffffff),read=o=>eth.read(base+o).value;
eth.exchange([],{connected:true,phyAddress:3},now);write(0x10,(3<<11)|(2<<6)|1);now+=.00003;eth.advance(now);assert.equal(read(0x14),7);
write(0x10,(4<<11)|(2<<6)|1);now+=.00003;eth.advance(now);assert.equal(read(0x14),65535,'absent PHY reads all ones');
write(0x1010,0x10000000);write(0,8);write(0x1018,0x2000);now+=.00003;eth.advance(now);
assert(read(0x1014)&0x2000,'CCM DMA descriptor produces fatal bus error');assert.equal(read(0x1018)&0x2002,0,'fatal bus error stops DMA');
eth.reset();gated=true;write(0,12);assert.equal(read(0),0);gated=false;assert.equal(read(0)&12,0);
// Two chained TX segments followed by a two-buffer RX ring. Descriptor
// ownership, interrupt enables and accepted-time publication are observable.
eth.reset();const addr=0x20000000,frame=arp.concat(Array(60-arp.length).fill(0));
function mem(at,value){view.setUint32(at,value>>>0,true);}
ram.set(frame.slice(0,24),256);ram.set(frame.slice(24),512);
mem(0,0x90100000);mem(4,24);mem(8,addr+256);mem(12,addr+32);
mem(32,0xe0100000);mem(36,frame.length-24);mem(40,addr+512);mem(44,addr);
write(0x1010,addr);write(0x101c,0x10001);write(0,8);write(0x1018,0x2000);now+=30e-6;eth.advance(now);
assert.equal(eth.exchange([],{connected:true,phyAddress:3},now-1e-6).length,0,'unconfirmed TX stays private');
const transmitted=eth.exchange([],{connected:true,phyAddress:3},now);assert.equal(transmitted.length,1);
assert.deepEqual([...transmitted[0].bytes],frame);assert.equal(view.getUint32(0,true)>>>31,0);assert.equal(view.getUint32(32,true)>>>31,0);
assert(irqs.includes(77),'ETH IRQ number');assert(read(0x1014)&1);write(0x1014,0x10005);assert.equal(read(0x1014)&0x10005,0,'DMA status is W1C');
// An empty TX ring suspends descriptor polling. OWN and W1C alone cannot
// restart it; the firmware must issue a poll demand, as specified by RM0090.
mem(0,0x90100000);mem(32,0xe0100000);now+=30e-6;eth.advance(now);
assert.equal(eth.exchange([],{connected:true,phyAddress:3},now).length,0);
assert.equal(eth.next(),Infinity,'suspended TX and an empty RX FIFO have no periodic deadline');
write(0x1004,0);now+=30e-6;eth.advance(now);
assert.equal(eth.exchange([],{connected:true,phyAddress:3},now).length,1,'poll demand resumes the pending frame');
eth.reset();ram.fill(0);mem(0,0x80000000);mem(4,16|(16<<16));mem(8,addr+256);mem(12,addr+512);
mem(16,0x80000000);mem(20,16|(16<<16)|0x8000);mem(24,addr+768);mem(28,addr+1024);
write(0x100c,addr);write(4,1);write(0,0x02000004);write(0x1018,2);write(0x101c,0x10040);
eth.exchange([frame],{connected:true,phyAddress:3},now);now+=30e-6;eth.advance(now);
assert(view.getUint32(0,true)&512,'first RX descriptor');const last=view.getUint32(16,true);assert(last&256,'last RX descriptor');
assert.equal(last>>>16,frame.length);assert.deepEqual([...ram.slice(256,272),...ram.slice(512,528),...ram.slice(768,784),...ram.slice(1024,1036)],frame);
assert(read(0x1014)&64);assert.equal(eth.presentation().rxDescriptor,addr,'end of ring wraps');
assert.equal(context.createSTM32Ethernet({...env,f4:false}),null,'F103 has no Ethernet MAC');
console.log('STM32F427 HAL ETH/lwIP: ARP, binary UDP, ICMP, hardware checksums, confirmed-time output, MDIO, clock gating and DMA bus faults passed');
