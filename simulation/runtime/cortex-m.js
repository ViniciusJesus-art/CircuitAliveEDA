/* Functional ARMv7-M interpreter for CircuitAliveEDA.
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Memory and peripherals are supplied by the SoC. Unsupported encodings fail
 * with the instruction address; they must never behave like successful NOPs.
 */
(function(global) {
  'use strict';
  const sx=(v,n)=>(v<<(32-n))>>(32-n), ror=(v,n)=>((v>>>n)|(v<<(32-n)))>>>0;
  class CortexM {
    constructor(bus) { this.bus=bus;this.r=new Uint32Array(16);this.reset(); }
    reset() {
      this.r.fill(0);this.n=this.z=this.c=this.v=false;this.it=0;this.ipsr=0;
      this.primask=this.basepri=this.faultmask=this.control=0;this.msp=this.psp=0;
      this.sleeping=false;this.event=false;this.exclusive=null;
      this.fp=new Uint32Array(32);this.fpscr=0;this.fpccr=0xc0000000;this.fpdscr=0;this.q=false;this.ge=0;
      this.lazyFrames=[];this.fpcar=0;
      const vector=this.bus.resetVector??0x08000000;
      this.r[13]=this.bus.read(vector,4);this.msp=this.r[13];
      const entry=this.bus.read(vector+4,4);
      if(!(entry&1))throw new Error('Invalid Cortex-M reset vector (Thumb bit is clear)');
      if((this.r[13]&3)||!this.bus.validSP(this.r[13]))throw new Error('Initial Cortex-M stack is outside SRAM');
      this.r[15]=entry&~1;
    }
    flags(value) { value>>>=0;this.n=!!(value&0x80000000);this.z=value===0;return value; }
    add(a,b,carry=0,flags=true) {
      a>>>=0;b>>>=0;const sum=a+b+carry,result=sum>>>0;
      if(flags){this.flags(result);this.c=sum>0xffffffff;this.v=!!((~(a^b)&(a^result))&0x80000000);}
      return result;
    }
    sub(a,b,flags=true) { return this.add(a,~b,1,flags); }
    condition(code) {
      switch(code){case 0:return this.z;case 1:return !this.z;case 2:return this.c;case 3:return !this.c;
      case 4:return this.n;case 5:return !this.n;case 6:return this.v;case 7:return !this.v;
      case 8:return this.c&&!this.z;case 9:return !this.c||this.z;case 10:return this.n===this.v;
      case 11:return this.n!==this.v;case 12:return !this.z&&this.n===this.v;
      case 13:return this.z||this.n!==this.v;case 14:return true;default:return false;}
    }
    shift(value,type,amount,immediate=false,setCarry=true) {
      value>>>=0;let carry=this.c,result=value;
      if(immediate&&amount===0){if(type===1||type===2)amount=32;else if(type===3){carry=!!(value&1);result=((this.c?0x80000000:0)|(value>>>1))>>>0;if(setCarry)this.c=carry;return result;}}
      if(amount){
        if(type===0){carry=amount<=32?!!(value&(1<<(32-amount))):false;result=amount<32?value<<amount:0;}
        if(type===1){carry=amount<=32?!!(value&(1<<(amount-1))):false;result=amount<32?value>>>amount:0;}
        if(type===2){carry=!!(value&(1<<(Math.min(amount,32)-1)));result=(value|0)>>Math.min(amount,31);}
        if(type===3){result=ror(value,amount&31);carry=!!(result&0x80000000);}
      }
      if(setCarry)this.c=carry;return result>>>0;
    }
    xpsr() { return ((this.n?0x80000000:0)|(this.z?0x40000000:0)|(this.c?0x20000000:0)
      |(this.v?0x10000000:0)|(this.q?0x8000000:0)|((this.ge&15)<<16)|0x1000000|((this.it&3)<<25)|((this.it&0xfc)<<8)|this.ipsr)>>>0; }
    setFlags(value) { this.n=!!(value&0x80000000);this.z=!!(value&0x40000000);this.c=!!(value&0x20000000);this.v=!!(value&0x10000000);this.q=!!(value&0x8000000);this.ge=(value>>>16)&15; }
    special(id) {
      if(id<=7)return this.xpsr()&([0xf80f0000,0xf80f01ff,0xf90f0000,0xf90f01ff,0,0x1ff,0x01000000,0x010001ff][id]);
      if(id===8)return this.ipsr||!(this.control&2)?this.r[13]:this.msp;
      if(id===9)return !this.ipsr&&(this.control&2)?this.r[13]:this.psp;
      if(id===16)return this.primask;if(id===17||id===18)return this.basepri;
      if(id===19)return this.faultmask;if(id===20)return this.control;
      throw new Error('Unsupported Cortex-M special register '+id);
    }
    setSpecial(id,value) {
      if(!this.ipsr&&(this.control&1)&&id>=8){
        // Unprivileged firmware cannot change masks, stack registers or regain
        // privilege with MSR. CONTROL.SPSEL remains writable in thread mode.
        if(id===20)value|=1;else return;
      }
      if(id<=3){const ge=this.ge;this.setFlags(value);this.ge=ge;return;}
      if(id===8){this.msp=value&~3;if(this.ipsr||!(this.control&2))this.r[13]=this.msp;return;}
      if(id===9){this.psp=value&~3;if(!this.ipsr&&(this.control&2))this.r[13]=this.psp;return;}
      if(id===16){this.primask=value&1;return;}if(id===17){this.basepri=value&255;return;}
      if(id===18){if(value&&(!this.basepri||value<this.basepri))this.basepri=value&255;return;}
      if(id===19){this.faultmask=value&1;return;}
      if(id===20){
        if(!this.ipsr&&((this.control^value)&2)){
          if(this.control&2){this.psp=this.r[13];this.r[13]=this.msp;}else{this.msp=this.r[13];this.r[13]=this.psp;}
        }
        this.control=value&(this.bus.fpu?7:3);return;
      }
      throw new Error('Unsupported Cortex-M special register write '+id);
    }
    exception(number,vectorBase) {
      const r=this.r,old=this.ipsr,process=!old&&!!(this.control&2),align=r[13]&4;
      const floating=this.bus.fpu&&!!(this.control&4),sp=((r[13]-(floating?104:32))&~7)>>>0;
      const frame=[r[0],r[1],r[2],r[3],r[12],r[14],r[15],this.xpsr()|(align?512:0)];
      for(let i=0;i<8;i++)this.bus.write(sp+i*4,frame[i],4);
      const lazy=floating&&(this.fpccr&0x40000000);
      if(lazy){this.lazyFrames.push({sp,fp:new Uint32Array(this.fp.slice(0,16)),fpscr:this.fpscr});this.fpccr|=1;this.fpcar=sp+32;}
      else if(floating){for(let i=0;i<16;i++)this.bus.write(sp+32+i*4,this.fp[i],4);this.bus.write(sp+96,this.fpscr,4);this.bus.write(sp+100,0,4);}
      if(process){this.psp=sp;r[13]=this.msp;}else{r[13]=sp;this.msp=sp;}
      r[14]=old?0xfffffff1:process?0xfffffffd:0xfffffff9;
      if(floating)r[14]&=~16;this.control&=~4;if(!lazy)this.fpscr=this.fpdscr;
      const handler=this.bus.read((vectorBase+number*4)>>>0,4);
      if(!(handler&1))throw new Error('Invalid Cortex-M exception vector '+number);
      r[15]=handler&~1;this.ipsr=number;this.it=0;this.sleeping=false;this.exclusive=null;
    }
    branch(value) {
      value>>>=0;
      if(this.ipsr&&value>=0xffffffe0){
        if(![0xfffffff1,0xfffffff9,0xfffffffd,...(this.bus.fpu?[0xffffffe1,0xffffffe9,0xffffffed]:[])].includes(value))throw new Error('Unsupported exception return');
        const r=this.r,process=!!(value&4),sp=process?this.psp:r[13],frame=[];
        for(let i=0;i<8;i++)frame.push(this.bus.read(sp+i*4,4));
        if(!(frame[7]&0x1000000))throw new Error('Invalid exception return xPSR');
        const old=this.ipsr;[r[0],r[1],r[2],r[3],r[12],r[14],r[15]]=frame;
        this.setFlags(frame[7]);this.it=((frame[7]>>>25)&3)|((frame[7]>>>8)&0xfc);this.ipsr=frame[7]&511;
        const lazy=this.lazyFrames.findIndex(frame=>frame.sp===sp);
        const floating=!(value&16);if(floating){if(lazy>=0)this.lazyFrames.splice(lazy,1);else{for(let i=0;i<16;i++)this.fp[i]=this.bus.read(sp+32+i*4,4);this.fpscr=this.bus.read(sp+96,4);}this.control|=4;}else this.control&=~4;
        if(!this.lazyFrames.length)this.fpccr&=~1;
        const restored=(sp+(floating?104:32)+((frame[7]&512)?4:0))>>>0;
        if(process){this.msp=r[13];this.psp=restored;r[13]=restored;this.control|=2;}
        else{r[13]=restored;this.msp=restored;if(!this.ipsr)this.control&=~2;}
        this.bus.returned(old);return;
      }
      if(!(value&1)){this.bus.usageFault?.(1<<17,value);throw new Error('Cortex-M branch target is not Thumb: 0x'+value.toString(16));}
      this.r[15]=value&~1;
    }
    immediate(encoded) {
      const imm=encoded&255;
      if(!(encoded&0xc00)){
        switch((encoded>>8)&3){case 0:return imm;case 1:return (imm<<16)|imm;case 2:return (imm<<24)|(imm<<8);case 3:return imm*0x01010101;}
      }
      const value=ror(0x80|(encoded&127),(encoded>>7)&31);this.c=!!(value&0x80000000);return value;
    }
    fpDecode(bits) {
      const sign=bits>>>31,exponent=(bits>>>23)&255,fraction=bits&0x7fffff;
      if(exponent===255)return {sign,special:fraction?'nan':'inf',bits,signaling:!!fraction&&!(fraction&0x400000)};
      if(!exponent&&fraction&&(this.fpscr&0x1000000)){this.fpscr|=128;return {sign,m:0n,e:-149};}
      return {sign,m:BigInt(exponent?0x800000|fraction:fraction),e:exponent?exponent-150:-149};
    }
    fpNaN(...values) {const n=values.find(v=>v.special==='nan'&&v.signaling)||values.find(v=>v.special==='nan');
      if(n?.signaling||!n)this.fpscr|=1;return (this.fpscr&0x2000000)||!n?0x7fc00000:(n.bits|0x400000)>>>0;}
    fpPack(n,d,e,sign=0) {
      if(n<0n){n=-n;sign^=1;}if(!n)return sign?0x80000000:0;
      let power=n.toString(2).length-d.toString(2).length;
      if(power>=0?n<(d<<BigInt(power)):(n<<BigInt(-power))<d)power--;
      power+=e;let step=Math.max(-149,power-23),shift=e-step;
      let numerator=n,denominator=d;if(shift>=0)numerator<<=BigInt(shift);else denominator<<=BigInt(-shift);
      let q=numerator/denominator,remainder=numerator%denominator;const mode=(this.fpscr>>>22)&3;
      if(remainder){this.fpscr|=16;if(mode===0?(remainder*2n>denominator||remainder*2n===denominator&&!!(q&1n)):mode===1?!sign:mode===2?!!sign:false)q++;}
      if(q>=0x1000000n){q>>=1n;power++;step++;}
      if(power>127){this.fpscr|=20;const infinity=mode===0||mode===1&&!sign||mode===2&&sign;return ((sign<<31)|(infinity?0x7f800000:0x7f7fffff))>>>0;}
      if(power< -126&&q<0x800000n){if(remainder)this.fpscr|=8;if(q&&(this.fpscr&0x1000000)){this.fpscr|=8;return sign?0x80000000:0;}
        return ((sign<<31)|Number(q))>>>0;}
      const exponent=step+150;return ((sign<<31)|(exponent<<23)|(Number(q)&0x7fffff))>>>0;
    }
    fpAddBits(aBits,bBits) {
      const a=this.fpDecode(aBits),b=this.fpDecode(bBits);if(a.special==='nan'||b.special==='nan')return this.fpNaN(a,b);
      if(a.special==='inf'||b.special==='inf'){if(a.special===b.special&&a.sign!==b.sign)return this.fpNaN();return a.special==='inf'?aBits:bBits;}
      const e=Math.min(a.e,b.e),sum=(a.sign?-a.m:a.m)<<BigInt(a.e-e),other=(b.sign?-b.m:b.m)<<BigInt(b.e-e);
      const value=sum+other,sign=value<0n?1:value===0n?(a.sign===b.sign?a.sign:((this.fpscr>>>22)&3)===2?1:0):0;
      return this.fpPack(value<0n?-value:value,1n,e,sign);
    }
    fpMulBits(aBits,bBits) {
      const a=this.fpDecode(aBits),b=this.fpDecode(bBits),sign=a.sign^b.sign;
      if(a.special==='nan'||b.special==='nan')return this.fpNaN(a,b);
      if(a.special==='inf'||b.special==='inf'){if(!a.special&&!a.m||!b.special&&!b.m)return this.fpNaN();return ((sign<<31)|0x7f800000)>>>0;}
      return this.fpPack(a.m*b.m,1n,a.e+b.e,sign);
    }
    fpFused(aBits,bBits,cBits) {
      const a=this.fpDecode(aBits),b=this.fpDecode(bBits),c=this.fpDecode(cBits),sign=a.sign^b.sign;
      if(a.special||b.special||c.special){const product=this.fpMulBits(aBits,bBits);return this.fpAddBits(product,cBits);}
      const product=a.m*b.m,exponent=a.e+b.e,e=Math.min(exponent,c.e);
      const value=((sign?-product:product)<<BigInt(exponent-e))+((c.sign?-c.m:c.m)<<BigInt(c.e-e));
      return this.fpPack(value<0n?-value:value,1n,e,value<0n?1:value===0n?(sign===c.sign?sign:((this.fpscr>>>22)&3)===2?1:0):0);
    }
    fpDivide(aBits,bBits) {
      const a=this.fpDecode(aBits),b=this.fpDecode(bBits),sign=a.sign^b.sign;
      if(a.special==='nan'||b.special==='nan')return this.fpNaN(a,b);
      if(a.special==='inf'&&b.special==='inf'||!a.special&&!b.special&&!a.m&&!b.m)return this.fpNaN();
      if(a.special==='inf')return ((sign<<31)|0x7f800000)>>>0;if(b.special==='inf')return sign?0x80000000:0;
      if(!b.m){this.fpscr|=2;return ((sign<<31)|0x7f800000)>>>0;}return this.fpPack(a.m,b.m,a.e-b.e,sign);
    }
    fpSqrt(bits) {
      const a=this.fpDecode(bits);if(a.special==='nan')return this.fpNaN(a);if(a.sign&&(a.m||a.special))return this.fpNaN();
      if(a.special||!a.m)return bits;
      const power=Math.floor((a.m.toString(2).length-1+a.e)/2),step=Math.max(-149,power-23),shift=a.e-2*step;
      const n=shift>=0?a.m<<BigInt(shift):a.m,d=shift<0?1n<<BigInt(-shift):1n,integer=n/d;
      let q=1n<<BigInt(Math.ceil(integer.toString(2).length/2));for(;;){const next=(q+integer/q)>>1n;if(next>=q)break;q=next;}
      if(q*q*d!==n){this.fpscr|=16;const mode=(this.fpscr>>>22)&3,compare=4n*n-d*(2n*q+1n)**2n;
        if(mode===1||mode===0&&(compare>0n||compare===0n&&!!(q&1n)))q++;}
      return this.fpPack(q,1n,step);
    }
    fpInteger(bits,signed,truncate,scale=0,width=32) {
      const min=signed?-(1n<<BigInt(width-1)):0n,max=(1n<<BigInt(width-(signed?1:0)))-1n;
      const a=this.fpDecode(bits);if(a.special){this.fpscr|=1;return a.special==='nan'?0:Number(BigInt.asUintN(width,a.sign?min:max));}
      a.e+=scale;
      let n=a.m,d=1n;if(a.e>=0)n<<=BigInt(a.e);else d<<=BigInt(-a.e);let q=n/d,rem=n%d;
      const mode=truncate?3:(this.fpscr>>>22)&3;if(rem&&(mode===0?(rem*2n>d||rem*2n===d&&!!(q&1n)):mode===1?!a.sign:mode===2?!!a.sign:false))q++;
      if(a.sign)q=-q;
      if(q<min||q>max){this.fpscr|=1;q=q<min?min:max;}else if(rem)this.fpscr|=16;return Number(BigInt.asUintN(width,q));
    }
    fpHalf(bits,toHalf) {
      const alternative=!!(this.fpscr&0x04000000);
      if(!toHalf){const sign=(bits>>>15)&1,exponent=(bits>>>10)&31,fraction=bits&1023;
        if(exponent===31&&!alternative){if(!fraction)return ((sign<<31)|0x7f800000)>>>0;
          if(!(fraction&512))this.fpscr|=1;return this.fpscr&0x2000000?0x7fc00000:((sign<<31)|0x7fc00000|(fraction<<13))>>>0;}
        return this.fpPack(BigInt(exponent?1024+fraction:fraction),1n,exponent?exponent-25:-24,sign);
      }
      const a=this.fpDecode(bits),sign=a.sign<<15;
      if(a.special){if(alternative){this.fpscr|=1;return a.special==='nan'?sign:sign|32767;}
        if(a.special==='inf')return sign|0x7c00;if(a.signaling)this.fpscr|=1;
        return this.fpscr&0x2000000?0x7e00:sign|0x7e00|((a.bits>>>13)&1023);}
      if(!a.m)return sign;
      let power=a.m.toString(2).length-1+a.e,step=Math.max(-24,power-10),shift=a.e-step;
      const n=shift>=0?a.m<<BigInt(shift):a.m,d=shift<0?1n<<BigInt(-shift):1n;
      let q=n/d;const rem=n%d,mode=(this.fpscr>>>22)&3;
      if(rem){this.fpscr|=16;if(power< -14)this.fpscr|=8;
        if(mode===0?(rem*2n>d||rem*2n===d&&!!(q&1n)):mode===1?!a.sign:mode===2?!!a.sign:false)q++;}
      if(q>=2048n){q>>=1n;power++;step++;}
      if(power>(alternative?16:15)){
        this.fpscr|=alternative?1:20;
        if(alternative)return sign|32767;
        return sign|((mode===0||mode===1&&!a.sign||mode===2&&a.sign)?0x7c00:0x7bff);
      }
      return sign|(q<1024n?Number(q):((step+25)<<10)|(Number(q)&1023));
    }
    fpStep(h,lo,pc) {
      if(!this.bus.fpu||this.bus.fpuAllowed&&!this.bus.fpuAllowed()){
        this.bus.usageFault?.(1<<19,pc);throw new Error('FPU is unavailable or CPACR access is disabled at 0x'+pc.toString(16));}
      if(this.lazyFrames.length){for(const frame of this.lazyFrames){for(let i=0;i<16;i++)this.bus.write(frame.sp+32+i*4,frame.fp[i],4);this.bus.write(frame.sp+96,frame.fpscr,4);this.bus.write(frame.sp+100,0,4);}
        this.lazyFrames=[];this.fpccr&=~1;this.fpscr=this.fpdscr;}
      const r=this.r,fp=this.fp,d=((lo>>>12)&15)*2+((h>>>6)&1),n=(h&15)*2+((lo>>>7)&1),m=(lo&15)*2+((lo>>>5)&1),rt=lo>>>12;
      if(this.fpccr&0x80000000)this.control|=4;
      if(h===0xeef1&&(lo&0xfff)===0xa10){if(rt===15){this.n=!!(this.fpscr&0x80000000);this.z=!!(this.fpscr&0x40000000);this.c=!!(this.fpscr&0x20000000);this.v=!!(this.fpscr&0x10000000);}else r[rt]=this.fpscr;return 1;}
      if(h===0xeee1&&(lo&0xfff)===0xa10){this.fpscr=r[rt]&0xffc0009f;return 1;}
      if((h&0xffe0)===0xee00&&(lo&0xf7f)===0xa10){if(h&16)r[rt]=fp[n];else fp[n]=r[rt];return 1;}
      if((h&0xffe0)===0xec40&&(lo&0xed0)===0xa10){const index=(lo&15)*2+((lo&256)?0:(lo>>>5)&1);if(index>=31)throw new Error('Invalid FPU register pair');if(h&16){r[rt]=fp[index];r[h&15]=fp[index+1];}else{fp[index]=r[rt];fp[index+1]=r[h&15];}return 1;}
      if((h&0xfe00)===0xec00&&(lo&0xe00)===0xa00){const double=!!(lo&256),index=double?((lo>>>12)&15)*2:d,base=(h&15)===15?(pc+4)&~3:r[h&15],up=!!(h&128),pre=!!(h&256),writeback=!!(h&32),load=!!(h&16),offset=(lo&255)*4;
        const single=pre&&!writeback,count=single?(double?2:1):lo&255;if(index+count>32||!count)throw new Error('Invalid FPU register transfer');
        let address=single?(base+(up?offset:-offset))>>>0:up?base:(base-offset)>>>0;
        for(let i=0;i<count;i++){if(load)fp[index+i]=this.bus.read(address+i*4,4);else this.bus.write(address+i*4,fp[index+i],4);}
        if(writeback)r[h&15]=(base+(up?offset:-offset))>>>0;return count+1;
      }
      if((h&0xff00)===0xee00&&(lo&0xf00)===0xa00&&!(lo&16)){
        const op=(h>>>4)&11,secondary=h&15;let result;
        if(op===11){
          if(!(lo&64)){const imm=((h&15)<<4)|(lo&15),b=(imm>>>6)&1,exp=((1-b)<<7)|(b?124:0)|((imm>>>4)&3);fp[d]=((imm&128)<<24)|(exp<<23)|((imm&15)<<19);return 1;}
          if(secondary===0){fp[d]=(lo&128)?fp[m]&0x7fffffff:fp[m];return 1;}
          if(secondary===1){fp[d]=(lo&128)?this.fpSqrt(fp[m]):fp[m]^0x80000000;return 4;}
          if(secondary===2||secondary===3){const top=!!(lo&128);
            if(secondary===2)fp[d]=this.fpHalf(top?fp[m]>>>16:fp[m]&65535,false);
            else{const half=this.fpHalf(fp[m],true);fp[d]=top?((fp[d]&65535)|(half<<16))>>>0:((fp[d]&0xffff0000)|half)>>>0;}return 2;}
          if(secondary===4||secondary===5){const a=this.fpDecode(fp[d]),b=this.fpDecode(secondary===5?0:fp[m]);let flags;
            if(a.special==='nan'||b.special==='nan'){flags=0x30000000;if(a.signaling||b.signaling||(lo&128))this.fpscr|=1;}
            else{const buffer=new ArrayBuffer(4),u=new Uint32Array(buffer),f=new Float32Array(buffer);u[0]=fp[d];const av=f[0];u[0]=secondary===5?0:fp[m];flags=av===f[0]?0x60000000:av<f[0]?0x80000000:0x20000000;}
            this.fpscr=((this.fpscr&0x0fffffff)|flags)>>>0;return 1;}
          if(secondary===8){const signed=!!(lo&128),value=signed?BigInt(fp[m]|0):BigInt(fp[m]);fp[d]=this.fpPack(value,1n,0);return 2;}
          if(secondary===12||secondary===13){fp[d]=this.fpInteger(fp[m],secondary===13,!!(lo&128));return 2;}
          if([10,11,14,15].includes(secondary)){const width=lo&128?32:16,scale=width-(((lo&15)<<1)|((lo>>>5)&1)),signed=!(secondary&1);
            if(secondary>=14)fp[d]=this.fpInteger(fp[d],signed,true,scale,width);
            else{const raw=width===16?(signed?sx(fp[d]&65535,16):fp[d]&65535):signed?fp[d]|0:fp[d];fp[d]=this.fpPack(BigInt(raw),1n,-scale);}return 2;}
        }else if(op===3)result=this.fpAddBits(fp[n],(fp[m]^((lo&64)?0x80000000:0))>>>0);
        else if(op===2)result=(this.fpMulBits(fp[n],fp[m])^((lo&64)?0x80000000:0))>>>0;
        else if(op===8)result=this.fpDivide(fp[n],fp[m]);
        else if(op===0||op===1){const product=this.fpMulBits(fp[n],fp[m]);result=this.fpAddBits(fp[d],(product^((lo&64)?0x80000000:0))>>>0);if(op===1)result^=0x80000000;}
        else if(op===10||op===9){result=this.fpFused(fp[n],(fp[m]^((lo&64)?0x80000000:0))>>>0,(fp[d]^(op===9?0x80000000:0))>>>0);}
        if(result!==undefined){fp[d]=result;return op===8?14:3;}
      }
      this.bus.usageFault?.(1<<16,pc);throw new Error('Unsupported FPU instruction at 0x'+pc.toString(16)+': '+h.toString(16)+' '+lo.toString(16));
    }
    step() {
      const fetch=this.bus.fetch||this.bus.read;
      const r=this.r,pc=r[15],h=fetch(pc,2),wide=(h&0xf800)>=0xe800;
      const lo=wide?fetch(pc+2,2):0,oldIt=this.it;
      r[15]=(pc+(wide?4:2))>>>0;
      if(oldIt)this.it=(oldIt&7)?((oldIt&0xe0)|((oldIt<<1)&31)):0;
      if(oldIt&&!this.condition(oldIt>>4))return 1;
      const reg=n=>n===15?(pc+4)>>>0:r[n],nf=!oldIt;
      const put=(n,v)=>{if(n===15)this.branch(v);else r[n]=v;};
      const fail=()=>{this.bus.usageFault?.(1<<16,pc);throw new Error('Unsupported ARM instruction at 0x'+pc.toString(16)+': '+h.toString(16)+(wide?' '+lo.toString(16):''));};
      if(!wide){
        const d=h&7,n=(h>>3)&7,m=(h>>6)&7,imm=h&255;
        if((h&0xe000)===0){
          if((h&0x1800)!==0x1800){const type=(h>>11)&3,v=this.shift(r[n],type,(h>>6)&31,true,nf);r[d]=nf?this.flags(v):v;}
          else{const b=(h&0x400)?m:r[m];r[d]=(h&0x200)?this.sub(r[n],b,nf):this.add(r[n],b,0,nf);}return 1;
        }
        if((h&0xe000)===0x2000){const dn=(h>>8)&7,op=(h>>11)&3;
          if(op===0)r[dn]=nf?this.flags(imm):imm;if(op===1)this.sub(r[dn],imm);
          if(op===2)r[dn]=this.add(r[dn],imm,0,nf);if(op===3)r[dn]=this.sub(r[dn],imm,nf);return 1;}
        if((h&0xfc00)===0x4000){
          const op=(h>>6)&15,a=r[d],b=r[n];let v;
          switch(op){case 0:v=a&b;break;case 1:v=a^b;break;
          case 2:case 3:case 4:case 7:v=this.shift(a,op===7?3:op-2,b&255,false,nf);break;
          case 5:r[d]=this.add(a,b,+this.c,nf);return 1;case 6:r[d]=this.add(a,~b,+this.c,nf);return 1;
          case 8:this.flags(a&b);return 1;case 9:r[d]=this.sub(0,b,nf);return 1;
          case 10:this.sub(a,b);return 1;case 11:this.add(a,b);return 1;
          case 12:v=a|b;break;case 13:v=Math.imul(a,b);break;case 14:v=a&~b;break;case 15:v=~b;break;}
          r[d]=nf?this.flags(v):v;return 1;
        }
        if((h&0xfc00)===0x4400){const dn=(h&7)|((h>>4)&8),mn=(h>>3)&15,op=(h>>8)&3;
          if(op===0){const value=(reg(dn)+reg(mn))>>>0;if(dn===15)r[15]=value&~1;else r[dn]=value;}
          if(op===1)this.sub(reg(dn),reg(mn));
          if(op===2){if(dn===15)r[15]=reg(mn)&~1;else r[dn]=reg(mn);}
          if(op===3){const dest=reg(mn);if(h&0x80)r[14]=(pc+2)|1;this.branch(dest);}return op===3?3:1;}
        if((h&0xf800)===0x4800){r[(h>>8)&7]=this.bus.read(((pc+4)&~3)+(imm<<2),4);return 2;}
        if((h&0xf000)===0x5000){const op=(h>>9)&7,addr=(r[n]+r[m])>>>0;
          if(op<3)this.bus.write(addr,r[d],[4,2,1][op]);else{const size=[1,4,2,1,2][op-3],v=this.bus.read(addr,size);r[d]=op===3?sx(v,8):op===7?sx(v,16):v;}return 2;}
        if((h&0xe000)===0x6000||(h&0xf000)===0x8000){const size=(h&0xf000)===0x8000?2:(h&0x1000)?1:4;
          const addr=(r[n]+((h>>6)&31)*size)>>>0;if(h&0x800)r[d]=this.bus.read(addr,size);else this.bus.write(addr,r[d],size);return 2;}
        if((h&0xf000)===0x9000){const dn=(h>>8)&7,addr=(r[13]+imm*4)>>>0;
          if(h&0x800)r[dn]=this.bus.read(addr,4);else this.bus.write(addr,r[dn],4);return 2;}
        if((h&0xf000)===0xa000){r[(h>>8)&7]=((h&0x800?r[13]:(pc+4)&~3)+imm*4)>>>0;return 1;}
        if((h&0xff00)===0xb000){r[13]=(r[13]+((h&0x80)?-1:1)*(h&127)*4)>>>0;return 1;}
        if((h&0xf500)===0xb100){if((r[d]===0)===!(h&0x800))r[15]=(pc+4+((h>>3)&31)*2+((h>>9)&1)*64)>>>0;return 1;}
        if((h&0xff00)===0xb200){const op=(h>>6)&3;r[d]=op===0?sx(r[n],16):op===1?sx(r[n],8):op===2?r[n]&65535:r[n]&255;return 1;}
        if((h&0xf600)===0xb400){const pop=!!(h&0x800),list=h&255,extra=!!(h&0x100),regs=[];
          for(let i=0;i<8;i++)if(list&(1<<i))regs.push(i);if(extra)regs.push(pop?15:14);
          let addr=pop?r[13]:(r[13]-regs.length*4)>>>0;if(!pop)r[13]=addr;
          let target;
          for(const i of regs){if(pop){const value=this.bus.read(addr,4);if(i===15)target=value;else r[i]=value;}else this.bus.write(addr,r[i],4);addr+=4;}
          if(pop)r[13]=addr;if(target!==undefined)this.branch(target);return 1+regs.length;
        }
        if((h&0xffe8)===0xb660){const disable=!!(h&0x10);if(this.ipsr||!(this.control&1)){if(h&2)this.primask=+disable;if(h&1)this.faultmask=+disable;}return 1;}
        if((h&0xff00)===0xba00){const op=(h>>6)&3,v=r[n];
          if(op===0)r[d]=((v>>>24)|((v>>>8)&0xff00)|((v<<8)&0xff0000)|(v<<24))>>>0;
          else if(op===1)r[d]=((v>>>8)&0x00ff00ff)|((v<<8)&0xff00ff00);
          else if(op===3)r[d]=sx(((v&255)<<8)|((v>>8)&255),16);else fail();return 1;}
        if((h&0xff00)===0xbf00){if(h&15){if(oldIt||((h>>4)&15)>=14)fail();this.it=h&255;}
          else{const hint=(h>>4)&15;if(hint===2){if(this.event)this.event=false;else this.sleeping=true;}
            else if(hint===3)this.sleeping=true;else if(hint===4)this.event=true;else if(hint>4)fail();if(this.sleeping)this.bus.sleep?.();}return 1;}
        if((h&0xf000)===0xc000){const load=!!(h&0x800),base=(h>>8)&7;let addr=r[base],count=0;
          for(let i=0;i<8;i++)if(h&(1<<i)){if(load)r[i]=this.bus.read(addr,4);else this.bus.write(addr,r[i],4);addr+=4;count++;}
          if(!load||!(h&(1<<base)))r[base]=addr;return 1+count;}
        if((h&0xf000)===0xd000){const cond=(h>>8)&15;if(cond===15){this.bus.svc();return 12;}if(cond===14)fail();
          if(this.condition(cond))r[15]=(pc+4+sx(imm<<1,9))>>>0;return 1;}
        if((h&0xf800)===0xe000){r[15]=(pc+4+sx((h&0x7ff)<<1,12))>>>0;return 3;}
        fail();
      }
      const n=h&15,d=(lo>>8)&15,m=lo&15;
      if((h&0xec00)===0xec00&&(lo&0xe00)===0xa00)return this.fpStep(h,lo,pc);
      if(h===0xf3ef&&(lo&0xf000)===0x8000){r[d]=this.special(lo&255);return 1;}
      if((h&0xfff0)===0xf380&&(lo&0xf3ff)===0x8000){if(lo&0x800)this.setSpecial(0,r[n]);if(lo&0x400)this.ge=(r[n]>>>16)&15;return 1;}
      if((h&0xfff0)===0xf380&&(lo&0xff00)===0x8800){this.setSpecial(lo&255,r[n]);return 1;}
      if(h===0xf3bf&&(lo&0xff0f)===0x8f0f){const op=(lo>>4)&15;if(op===2)this.exclusive=null;else if(![4,5,6].includes(op))fail();return 1;}
      if((h&0xf800)===0xf000&&(lo&0x8000)){
        const s=(h>>10)&1,j1=(lo>>13)&1,j2=(lo>>11)&1;
        if((lo&0xd000)===0x8000){const cond=(h>>6)&15;if(cond>=14)fail();
          const offset=sx((s<<20)|(j2<<19)|(j1<<18)|((h&63)<<12)|((lo&0x7ff)<<1),21);
          if(this.condition(cond))r[15]=(pc+4+offset)>>>0;return 3;}
        if((lo&0xd000)===0xd000||(lo&0xd000)===0x9000){const offset=sx((s<<24)|((1^(j1^s))<<23)|((1^(j2^s))<<22)|((h&1023)<<12)|((lo&2047)<<1),25);
          if(lo&0x4000)r[14]=(pc+4)|1;r[15]=(pc+4+offset)>>>0;return 3;}fail();
      }
      if((h&0xfbf0)===0xf240||(h&0xfbf0)===0xf2c0){const v=((h&15)<<12)|((h&0x400)<<1)|((lo>>4)&0x700)|(lo&255);
        r[d]=(h&0x80)?(r[d]&65535)|(v<<16):v;return 1;}
      if((h&0xfbf0)===0xf200||(h&0xfbf0)===0xf2a0){const v=((h&0x400)<<1)|((lo>>4)&0x700)|(lo&255),a=n===15?(pc+4)&~3:r[n];
        r[d]=(h&0x80)?this.sub(a,v,false):this.add(a,v,0,false);return 1;}
      if((h&0xfbd0)===0xf300||(h&0xfbd0)===0xf380){const unsigned=!!(h&128),width=(lo&31)+(unsigned?0:1),shift=((lo>>10)&28)|((lo>>6)&3);
        const sat=(value,bits)=>{const min=unsigned?0:-(2**(bits-1)),max=unsigned?2**bits-1:2**(bits-1)-1,result=Math.min(max,Math.max(min,value));if(result!==value)this.q=true;return result;};
        if((h&32)&&!shift){if(!this.bus.dsp)fail();let result=0;for(let lane=0;lane<2;lane++)result|=(sat(sx(r[n]>>>(lane*16),16),width)&65535)<<(lane*16);r[d]=result;}
        else{const value=(h&32)?(r[n]|0)>>shift:(r[n]<<shift)|0;r[d]=sat(value,width);}return 1;}
      if((h&0xfa00)===0xf000||(h&0xfe00)===0xea00){
        const immediate=(h&0xf800)===0xf000,op=(h>>5)&15,set=!!(h&16),oldCarry=this.c;
        let b;if(immediate)b=this.immediate(((h&0x400)<<1)|((lo>>4)&0x700)|(lo&255));
        else b=this.shift(reg(m),(lo>>4)&3,((lo>>10)&0x1c)|((lo>>6)&3),true,true);
        const shiftCarry=this.c;this.c=oldCarry;let result,a=reg(n),logical=false;
        switch(op){case 0:result=a&b;logical=true;break;case 1:result=a&~b;logical=true;break;
          case 2:result=n===15?b:a|b;logical=true;break;case 3:result=n===15?~b:a|~b;logical=true;break;
          case 4:result=a^b;logical=true;break;
          case 6:if(!this.bus.dsp)fail();result=(lo&32)?(a&0xffff0000)|(b&65535):(a&65535)|(b&0xffff0000);break;
          case 8:result=this.add(a,b,0,set);break;
          case 10:result=this.add(a,b,+oldCarry,set);break;case 11:result=this.add(a,~b,+oldCarry,set);break;
          case 13:result=this.sub(a,b,set);break;case 14:result=this.sub(b,a,set);break;default:fail();}
        if(set&&logical){this.flags(result);this.c=shiftCarry;}if(d!==15)r[d]=result;else if(!set)fail();return 1;
      }
      if((h&0xfbf0)===0xf340||(h&0xfbf0)===0xf3c0||(h&0xfbf0)===0xf360){const lsb=((lo>>10)&0x1c)|((lo>>6)&3);
        if((h&0xfbf0)===0xf360){const width=(lo&31)-lsb+1;if(width<=0)fail();const mask=width===32?0xffffffff:(2**width-1)<<lsb;
          r[d]=(r[d]&~mask)|((n===15?0:r[n]<<lsb)&mask);}
        else{const width=(lo&31)+1;if(lsb+width>32)fail();const value=(r[n]>>>lsb)&(width===32?0xffffffff:2**width-1);
          r[d]=(h&0x80)?value:sx(value,width);}return 1;}
      if((h&0xfe00)===0xf800){
        const load=!!(h&16),code=(h>>5)&7,signed=!!(h&0x100),size=[1,2,4][code&3];if(!size)fail();
        const rt=(lo>>12)&15,base=n===15?(pc+4)&~3:r[n];let addr,writeback=false;
        if(h&0x80)addr=(base+(lo&4095))>>>0;
        else if(n===15)addr=(base-(lo&4095))>>>0;
        else if(lo&0x800){const pre=!!(lo&0x400),offset=(lo&0x200)?lo&255:-(lo&255);
          addr=pre?(base+offset)>>>0:base;writeback=!!(lo&0x100);if(writeback)r[n]=(base+offset)>>>0;}
        else addr=(base+(r[m]<<((lo>>4)&3)))>>>0;
        if(load){if(rt===15&&size!==4)return 1;let value=this.bus.read(addr,size);if(signed)value=sx(value,size*8);put(rt,value);}
        else{if(signed)fail();this.bus.write(addr,reg(rt),size);}return 2;
      }
      if((h&0xfe40)===0xe800){const load=!!(h&16),decrement=!!(h&0x100),writeback=!!(h&32),regs=[];
        for(let i=0;i<16;i++)if(lo&(1<<i))regs.push(i);if(!regs.length)fail();
        const base=r[n];let addr=decrement?(base-regs.length*4)>>>0:base;
        // Apply writeback before a possible exception return through PC.
        if(writeback)r[n]=decrement?addr:(base+regs.length*4)>>>0;
        for(const i of regs){if(load)put(i,this.bus.read(addr,4));else this.bus.write(addr,reg(i),4);addr+=4;}return regs.length+1;
      }
      if((h&0xfff0)===0xe850&&(lo&0x0f00)===0x0f00){const addr=(r[n]+(lo&255)*4)>>>0;r[(lo>>12)&15]=this.bus.read(addr,4);this.exclusive=addr;return 2;}
      if((h&0xfff0)===0xe840){const addr=(r[n]+(lo&255)*4)>>>0,ok=this.exclusive===addr;this.exclusive=null;
        if(ok)this.bus.write(addr,r[(lo>>12)&15],4);r[d]=ok?0:1;return 2;}
      if((h&0xfff0)===0xe8d0&&(lo&0xffe0)===0xf000){const half=!!(lo&16),addr=(reg(n)+(r[m]<<(half?1:0)))>>>0;
        r[15]=(pc+4+this.bus.read(addr,half?2:1)*2)>>>0;return 3;}
      if((h&0xfe40)===0xe840){const load=!!(h&16),pre=!!(h&0x100),up=!!(h&0x80),wb=!!(h&32),rt=(lo>>12)&15;
        const base=n===15?(pc+4)&~3:r[n],offset=(lo&255)*4*(up?1:-1),addr=pre?(base+offset)>>>0:base;
        if(wb)r[n]=(base+offset)>>>0;if(load){r[rt]=this.bus.read(addr,4);r[d]=this.bus.read(addr+4,4);}
        else{this.bus.write(addr,r[rt],4);this.bus.write(addr+4,r[d],4);}return 3;}
      if((h&0xfff0)===0xfb00&&(lo&0x00e0)===0){const a=(lo>>12)&15,product=Math.imul(r[n],r[m]);r[d]=a===15?product:(lo&16)?r[a]-product:r[a]+product;return 1;}
      if(((h&0xfff0)===0xfb90||(h&0xfff0)===0xfbb0)&&(lo&0xf0f0)===0xf0f0){
        const signed=!(h&32),a=signed?r[n]|0:r[n],b=signed?r[m]|0:r[m];if(!b)this.bus.divzero?.();r[d]=b?Math.trunc(a/b):0;return 4;}
      if((h&0xff80)===0xfb80&&(lo&0x00f0)===0){const op=(h>>4)&7,a=op&2?BigInt(r[n]):BigInt(r[n]|0),b=op&2?BigInt(r[m]):BigInt(r[m]|0);
        const low=(lo>>12)&15,high=d;let result=a*b;if(op&4)result+=BigInt(r[low])+(BigInt(r[high])<<32n);
        result=BigInt.asUintN(64,result);r[low]=Number(result&0xffffffffn);r[high]=Number(result>>32n);return 3;}
      if((h&0xff80)===0xfa00&&(lo&0xf0f0)===0xf000){r[d]=this.shift(r[n],(h>>5)&3,r[m]&255,false,!!(h&16));if(h&16)this.flags(r[d]);return 1;}
      if((h&0xfff0)===0xfab0&&(lo&0xf0f0)===0xf080){r[d]=Math.clz32(r[m]);return 1;}
      if((h&0xfff0)===0xfa90&&(lo&0xf0c0)===0xf080){let v=r[m],op=(lo>>4)&3;
        if(op===0)v=(v>>>24)|((v>>>8)&0xff00)|((v<<8)&0xff0000)|(v<<24);
        if(op===1)v=((v>>>8)&0x00ff00ff)|((v<<8)&0xff00ff00);
        if(op===2){v=((v>>>1)&0x55555555)|((v&0x55555555)<<1);v=((v>>>2)&0x33333333)|((v&0x33333333)<<2);v=((v>>>4)&0x0f0f0f0f)|((v&0x0f0f0f0f)<<4);v=(v>>>24)|((v>>>8)&0xff00)|((v<<8)&0xff0000)|(v<<24);}
        if(op===3)v=sx(((v&255)<<8)|((v>>>8)&255),16);r[d]=v;return 1;}
      if((h&0xff80)===0xfa00&&(lo&0xf0c0)===0xf080){const op=(h>>4)&7,rotation=((lo>>4)&3)*8,v=ror(r[m],rotation),unsigned=!!(op&1);
        if(n!==15&&!this.bus.dsp)fail();
        if((op&6)===2){if(!this.bus.dsp)fail();let result=0;for(let lane=0;lane<2;lane++){const byte=(v>>>(lane*16))&255,extend=unsigned?byte:sx(byte,8),base=n===15?0:(r[n]>>>(lane*16))&65535;result|=((base+extend)&65535)<<(lane*16);}r[d]=result;}
        else{const width=op&4?8:16,byte=v&(2**width-1),extend=unsigned?byte:sx(byte,width);r[d]=(n===15?0:r[n])+extend;}return 1;}
      if(this.bus.dsp&&(h&0xfff0)===0xfa80&&(lo&0xf0c0)===0xf080){const op=(lo>>4)&3;
        const sat=value=>{const result=Math.min(0x7fffffff,Math.max(-0x80000000,value));if(result!==value)this.q=true;return result;};
        const b=(op&1)?sat((r[n]|0)*2):r[n]|0;r[d]=sat((r[m]|0)+((op&2)?-b:b));return 1;}
      if(this.bus.dsp&&(h&0xfff0)===0xfaa0&&(lo&0xf0f0)===0xf080){let value=0;for(let lane=0;lane<4;lane++)value|=(((this.ge&(1<<lane))?r[n]:r[m])>>>(lane*8)&255)<<(lane*8);r[d]=value;return 1;}
      if(this.bus.dsp&&(h&0xff80)===0xfa80&&(lo&0xf080)===0xf000){const op=(h>>4)&7,kind=(lo>>4)&7;
        if(![0,1,2,4,5,6].includes(op)||![0,1,2,4,5,6].includes(kind))fail();
        const width=op===0||op===4?8:16,lanes=32/width,unsigned=kind>=4,limit=2**width,mask=limit-1;let result=0,ge=0;
        for(let lane=0;lane<lanes;lane++){const other=(op===2||op===6)?lane^1:lane,aa=(r[n]>>>(lane*width))&mask,bb=(r[m]>>>(other*width))&mask;
          const a=unsigned?aa:sx(aa,width),b=unsigned?bb:sx(bb,width),subtract=op===4||op===5||op===2&&lane===0||op===6&&lane===1;
          const raw=a+(subtract?-b:b);let value=raw;
          if(kind===1||kind===5)value=Math.min(unsigned?mask:limit/2-1,Math.max(unsigned?0:-limit/2,value));
          else if(kind===2||kind===6)value=unsigned?((raw&(2*limit-1))>>>1):Math.floor(raw/2);
          else if(unsigned?(subtract?aa>=bb:raw>=limit):raw>=0)ge|=(width===16?3:1)<<(lane*(width/8));
          result|=(value&mask)<<(lane*width);
        }if(kind===0||kind===4)this.ge=ge;r[d]=result;return 1;}
      if(this.bus.dsp&&(h&0xff80)===0xfb00){const op=(h>>4)&7,acc=(lo>>12)&15;let result;
        if(op===1){const a=sx(r[n]>>>((lo&32)?16:0),16),b=sx(r[m]>>>((lo&16)?16:0),16);result=a*b+(acc===15?0:r[acc]|0);}
        else if(op===2||op===4){const a=r[n],b=(lo&16)?ror(r[m],16):r[m];result=sx(a,16)*sx(b,16)+(op===4?-1:1)*sx(a>>>16,16)*sx(b>>>16,16)+(acc===15?0:r[acc]|0);}
        else if(op===5||op===6){let product=BigInt(r[n]|0)*BigInt(r[m]|0),sum=acc===15?0n:BigInt(r[acc]|0)<<32n;
          sum=op===6?sum-product:sum+product;if(lo&16)sum+=0x80000000n;result=Number(BigInt.asUintN(32,sum>>32n));}
        else if(op===7){result=acc===15?0:r[acc];for(let lane=0;lane<4;lane++)result+=Math.abs((r[n]>>>(lane*8)&255)-(r[m]>>>(lane*8)&255));}
        else fail();if([1,2,4].includes(op)&&(result>0x7fffffff||result< -0x80000000))this.q=true;r[d]=result;return 1;}
      fail();
    }
  }
  global.CircuitAliveCortexM=Object.freeze({CortexM});
})(globalThis);
