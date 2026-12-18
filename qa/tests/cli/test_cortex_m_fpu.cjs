/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path'),vm=require('node:vm');
const context=vm.createContext({});vm.runInContext(fs.readFileSync(path.resolve(__dirname,'../../../simulation/runtime/cortex-m.js'),'utf8'),context);
const buffer=new ArrayBuffer(4),u=new Uint32Array(buffer),f=new Float32Array(buffer);
const bits=value=>{f[0]=value;return u[0];},value=word=>{u[0]=word;return f[0];};
function core(words=[]) {
  const flash=new Uint8Array(4096),ram=new Uint8Array(4096),view=new DataView(flash.buffer),rv=new DataView(ram.buffer);
  view.setUint32(0,0x20001000,true);view.setUint32(4,0x08000101,true);words.forEach((w,i)=>view.setUint16(256+2*i,w,true));
  const cpu=new context.CircuitAliveCortexM.CortexM({fpu:true,dsp:true,read(address,size){const v=address>=0x20000000?rv:view,offset=address-(address>=0x20000000?0x20000000:0x08000000);return size===4?v.getUint32(offset,true):v.getUint16(offset,true);},
    write(address,val){rv.setUint32(address-0x20000000,val,true);},validSP:()=>true,returned:()=>{}});
  return {cpu,view,rv};
}
{
  const {cpu}=core([0xeeb7,0x0a00,0xee30,0x0a81,0xee00,0x0a10,0xee11,0x1a10]);
  cpu.step();assert.equal(cpu.fp[0],bits(1));cpu.fp[1]=bits(1.5);cpu.fp[2]=bits(2.25);cpu.step();assert.equal(cpu.fp[0],bits(3.75));
  cpu.r[0]=bits(-7.5);cpu.step();assert.equal(cpu.fp[0],bits(-7.5));cpu.step();assert.equal(cpu.r[1],bits(2.25));
  assert(cpu.control&4);
}
{
  const {cpu}=core([0xeea0,0x0a81,0xeebd,0x0ae0,0xeeb8,0x3ae3,0xeef1,0xfa10]);
  cpu.fp[0]=bits(-1);cpu.fp[1]=0x3f800001;cpu.fp[2]=0x3f7ffffe;cpu.step();assert.equal(cpu.fp[0],0xa8800000,'fused result retains cancellation bits');
  cpu.fp[1]=bits(-7.75);cpu.step();assert.equal(cpu.fp[0],0xfffffff9);
  cpu.fp[7]=0xfffffffd;cpu.step();assert.equal(cpu.fp[6],bits(-3));
  cpu.fpscr=0x60000000;cpu.step();assert(cpu.z&&cpu.c&&!cpu.n&&!cpu.v);
}
{
  const {cpu}=core();
  for(const [mode,expected] of [[0,0x3f800000],[1,0x3f800001],[2,0x3f800000],[3,0x3f800000]]){
    cpu.fpscr=mode<<22;assert.equal(cpu.fpAddBits(bits(1),bits(2**-24)),expected);assert(cpu.fpscr&16);
  }
  cpu.fpscr=0;assert.equal(cpu.fpDivide(bits(1),bits(0)),0x7f800000);assert(cpu.fpscr&2);
  cpu.fpscr=0;assert.equal(cpu.fpSqrt(bits(-1)),0x7fc00000);assert(cpu.fpscr&1);
  cpu.fpscr=0x2000000;assert.equal(cpu.fpAddBits(0x7fc12345,bits(1)),0x7fc00000);
  cpu.fpscr=0;assert.equal(cpu.fpMulBits(0x00800000,bits(.5)),0x00400000);
  cpu.fpscr=0x1000000;assert.equal(cpu.fpMulBits(0x00800000,bits(.5)),0);assert(cpu.fpscr&8);
  cpu.fpscr=0;assert.equal(cpu.fpAddBits(0x80000000,0x80000000),0x80000000);
  assert.equal(cpu.fpSqrt(bits(-0)),0x80000000);
}
{
  const {cpu,view}=core([0xeeb7,0x0a00]);cpu.step();cpu.fp[15]=bits(15.5);cpu.fpscr=0x40000010;
  view.setUint32(60,0x08000201,true);view.setUint16(512,0xee30,true);view.setUint16(514,0x0a00,true);view.setUint16(516,0x4770,true);
  cpu.exception(15,0x08000000);assert.equal(cpu.r[14],0xffffffe9);assert.equal(cpu.r[13],0x20000f98);
  cpu.step();assert.equal(cpu.fp[0],bits(2));cpu.fp[15]=0;cpu.step();
  assert.equal(cpu.fp[0],bits(1));assert.equal(cpu.fp[15],bits(15.5));assert.equal(cpu.fpscr,0x40000010);assert.equal(cpu.r[13],0x20001000);
}
{
  const {cpu}=core();let state=0x12345678;
  function random(){state^=state<<13;state^=state>>>17;state^=state<<5;return state>>>0;}
  for(let i=0;i<5000;i++){
    const a=random(),b=random(),av=value(a),bv=value(b);if(!Number.isFinite(av)||!Number.isFinite(bv))continue;
    cpu.fpscr=0;assert.equal(cpu.fpAddBits(a,b),bits(Math.fround(av+bv)),'add '+a.toString(16)+' '+b.toString(16));
    cpu.fpscr=0;assert.equal(cpu.fpMulBits(a,b),bits(Math.fround(av*bv)),'mul');
    cpu.fpscr=0;assert.equal(cpu.fpDivide(a,b),bits(Math.fround(av/bv)),'divide');
    if(av>=0){cpu.fpscr=0;assert.equal(cpu.fpSqrt(a),bits(Math.fround(Math.sqrt(av))),'sqrt');}
  }
}
{
  const {cpu}=core([0xf301,0x0007,0xf3a3,0x120c,0xf325,0x0407,0xfa82,0xf081,0xfa87,0xf648,0xfaa7,0xf688,0xfb21,0xf002,0xfb51,0xf002,0xf382,0x8400,0xf3ef,0x8000]);
  cpu.r[1]=200;cpu.step();assert.equal(cpu.r[0],127);assert(cpu.q);
  cpu.q=false;cpu.r[3]=0xfffffff0;cpu.step();assert.equal(cpu.r[2],0);assert(cpu.q);
  cpu.r[5]=0x0080ff7f;cpu.step();assert.equal(cpu.r[4],0x007fff80);
  cpu.r[1]=0x7fffffff;cpu.r[2]=1;cpu.step();assert.equal(cpu.r[0],0x7fffffff);
  cpu.r[7]=0xff00ff00;cpu.r[8]=0x01010101;cpu.step();assert.equal(cpu.r[6],0x00010001);assert.equal(cpu.ge,10);
  cpu.r[7]=0x11112222;cpu.r[8]=0x33334444;cpu.step();assert.equal(cpu.r[6],0x11332244);
  cpu.r[1]=0x00020003;cpu.r[2]=0x00040005;cpu.step();assert.equal(cpu.r[0],23);
  cpu.r[1]=0xc0000000;cpu.r[2]=4;cpu.step();assert.equal(cpu.r[0],0xffffffff);
  cpu.r[2]=0x00050000;cpu.step();cpu.step();assert.equal(cpu.r[0]&0xf0000,0x50000);
}
console.log('Cortex-M4F: FP32 arithmetic/rounding/exceptions/fused/conversion/context and DSP saturation/SIMD/GE/multiply passed');
