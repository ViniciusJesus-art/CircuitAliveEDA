/* STM32 ADC sequencers and DMA controllers. SPDX-License-Identifier: GPL-3.0-or-later */
(function(global) {
  'use strict';
  const merge=(a,b,m)=>((a&~m)|(b&m))>>>0;
  const f1Requests={ADC1_rx:[1],SPI1_rx:[2],SPI1_tx:[3],SPI2_rx:[4],SPI2_tx:[5],USART1_tx:[4],USART1_rx:[5],
    USART2_tx:[7],USART2_rx:[6],USART3_tx:[2],USART3_rx:[3],I2C1_tx:[6],I2C1_rx:[7],I2C2_tx:[4],I2C2_rx:[5],
    TIM1_up:[5],TIM1_cc1:[2],TIM1_cc2:[3],TIM1_cc3:[6],TIM1_cc4:[4],TIM2_up:[2],TIM2_cc1:[5],TIM2_cc2:[7],TIM2_cc3:[1],TIM2_cc4:[7],
    TIM3_up:[3],TIM3_cc1:[6],TIM3_cc3:[2],TIM3_cc4:[3],TIM4_up:[7],TIM4_cc1:[1],TIM4_cc2:[4],TIM4_cc3:[5]};
  // [controller, stream, channel selection]. PAR remains the actual bus address;
  // a request must not invent another data register when firmware misconfigures it.
  const f4Requests={ADC1_rx:[[2,0,0],[2,4,0]],ADC2_rx:[[2,2,1],[2,3,1]],ADC3_rx:[[2,0,2],[2,1,2]],
    DAC1_tx:[[1,5,7]],DAC2_tx:[[1,6,7]],
    USART1_rx:[[2,2,4],[2,5,4]],USART1_tx:[[2,7,4]],USART2_rx:[[1,5,4]],USART2_tx:[[1,6,4]],USART3_rx:[[1,1,4]],USART3_tx:[[1,3,4]],
    UART4_rx:[[1,2,4]],UART4_tx:[[1,4,4]],UART5_rx:[[1,0,4]],UART5_tx:[[1,7,4]],USART6_rx:[[2,1,5],[2,2,5]],USART6_tx:[[2,6,5],[2,7,5]],
    UART7_rx:[[1,3,5]],UART7_tx:[[1,1,5]],UART8_rx:[[1,6,5]],UART8_tx:[[1,0,5]],
    SPI1_rx:[[2,0,3],[2,2,3]],SPI1_tx:[[2,3,3],[2,5,3]],SPI2_rx:[[1,3,0]],SPI2_tx:[[1,4,0]],SPI3_rx:[[1,0,0],[1,2,0]],SPI3_tx:[[1,5,0],[1,7,0]],
    SPI4_rx:[[2,0,4],[2,3,5]],SPI4_tx:[[2,1,4],[2,4,5]],SPI5_rx:[[2,3,2],[2,5,7]],SPI5_tx:[[2,4,2],[2,6,7]],SPI6_rx:[[2,6,1]],SPI6_tx:[[2,5,1]],
    I2C1_rx:[[1,0,1],[1,5,1]],I2C1_tx:[[1,6,1],[1,7,1]],I2C2_rx:[[1,2,7],[1,3,7]],I2C2_tx:[[1,7,7]],I2C3_rx:[[1,2,3]],I2C3_tx:[[1,4,3]],
    TIM1_up:[[2,5,6]],TIM2_up:[[1,1,3],[1,7,3]],TIM3_up:[[1,2,5]],TIM4_up:[[1,6,2]],TIM5_up:[[1,0,6],[1,6,6]],TIM6_up:[[1,1,7]],TIM7_up:[[1,2,1],[1,4,1]],TIM8_up:[[2,1,7]],
    TIM1_cc1:[[2,1,6],[2,3,6],[2,6,0]],TIM1_cc2:[[2,2,6],[2,6,0]],TIM1_cc3:[[2,6,6],[2,6,0]],TIM1_cc4:[[2,4,6]],
    TIM2_cc1:[[1,5,3]],TIM2_cc2:[[1,6,3]],TIM2_cc3:[[1,1,3]],TIM2_cc4:[[1,6,3],[1,7,3]],TIM3_cc1:[[1,4,5]],TIM3_cc2:[[1,5,5]],TIM3_cc3:[[1,7,5]],TIM3_cc4:[[1,2,5]],
    TIM4_cc1:[[1,0,2]],TIM4_cc2:[[1,3,2]],TIM4_cc3:[[1,7,2]],TIM5_cc1:[[1,2,6]],TIM5_cc2:[[1,4,6]],TIM5_cc3:[[1,0,6]],TIM5_cc4:[[1,1,6],[1,3,6]],
    TIM8_cc1:[[2,2,0],[2,2,7]],TIM8_cc2:[[2,2,0],[2,3,7]],TIM8_cc3:[[2,2,0],[2,4,7]],TIM8_cc4:[[2,7,7]],
    SDIO_rx:[[2,3,4],[2,6,4]],SDIO_tx:[[2,3,4],[2,6,4]],DCMI_rx:[[2,1,1],[2,7,1]],
    SAI1A_rx:[[2,1,0],[2,3,0]],SAI1A_tx:[[2,1,0],[2,3,0]],SAI1B_rx:[[2,4,1],[2,5,0]],SAI1B_tx:[[2,4,1],[2,5,0]]};
  global.createSTM32AnalogDMA=function(env) {
    const f4=env.f4,controllers=[],adcs=[];let queue=[],busy=false,common={0:0,4:0,8:0};
    const dac={control:0,status:0,holding:[0,0],output:[0,0],pending:[null,null],fresh:[false,false],noise:0xaaa,triangle:[0,0],direction:[1,1]};
    function dacEnabled(ch){return f4&&env.enabled('apb1',29)&&!!(dac.control&(1<<(ch*16)));}
    function dacPublish(ch,time){if(!env.dac)return;const supply=env.voltage('VCC');
      env.dac('PA'+(ch+4),dacEnabled(ch)?Math.max(0,Math.min(1,supply>0?dac.output[ch]/4095*env.referenceVoltage()/supply:0)):undefined,time);}
    function dacConvert(ch,time,triggered){if(!dacEnabled(ch))return;const cr=dac.control>>>(ch*16),mode=(cr>>6)&3,mamp=Math.min(11,(cr>>8)&15),amplitude=(1<<(mamp+1))-1;
      let wave=0;if(mode===1){wave=dac.noise&amplitude;const bit=((dac.noise>>11)^(dac.noise>>10)^(dac.noise>>9)^(dac.noise>>3))&1;dac.noise=((dac.noise<<1)|bit)&4095;}
      if(mode===2){wave=dac.triangle[ch];dac.triangle[ch]+=dac.direction[ch];if(dac.triangle[ch]>=amplitude){dac.triangle[ch]=amplitude;dac.direction[ch]=-1;}else if(dac.triangle[ch]<=0){dac.triangle[ch]=0;dac.direction[ch]=1;}}
      dac.pending[ch]={time:time+(triggered?3:1)/env.frequency('apb1'),value:(dac.holding[ch]+wave)&4095};
      if(triggered&&(cr&0x1000)){if(!dac.fresh[ch]){dac.status|=0x2000<<(ch*16);if(cr&0x2000)env.irq(70);}
        dac.fresh[ch]=false;request('DAC'+(ch+1),'tx');}
    }
    function dacTrigger(name,time){const triggers=['TIM6_trgo','TIM8_trgo','TIM7_trgo','TIM5_trgo','TIM2_trgo','TIM4_trgo','EXTI9','software'];
      for(let ch=0;ch<2;ch++){const cr=dac.control>>>(ch*16);if((cr&4)&&triggers[(cr>>3)&7]===name)dacConvert(ch,time,true);}}
    function dacRead(off){if(off===0)return dac.control;if(off===4)return 0;if(off===44||off===48)return dac.output[(off-44)>>2];if(off===52)return dac.status>>>0;
      if([8,20].includes(off))return dac.holding[off===8?0:1];if([12,24].includes(off))return dac.holding[off===12?0:1]<<4;if([16,28].includes(off))return dac.holding[off===16?0:1]>>>4;
      if(off===32)return (dac.holding[1]<<16)|dac.holding[0];if(off===36)return (dac.holding[1]<<20)|(dac.holding[0]<<4);if(off===40)return ((dac.holding[1]>>>4)<<8)|(dac.holding[0]>>>4);return 0;}
    function dacWrite(off,value,mask){const v=merge(dacRead(off),value,mask);
      if(off===0){const old=dac.control;dac.control=v;for(let ch=0;ch<2;ch++){if(!dacEnabled(ch))dac.pending[ch]=null;
          else if(!(old&(1<<(ch*16)))&&!(v&(4<<(ch*16))))dacConvert(ch,env.now(),false);dacPublish(ch,env.now());}return;}
      if(off===4){for(let ch=0;ch<2;ch++)if(value&(1<<ch)){const cr=dac.control>>>(ch*16);if((cr&4)&&((cr>>3)&7)===7)dacConvert(ch,env.now(),true);}return;}
      if(off===52){dac.status&=~(value&mask);return;}
      const set=(ch,data)=>{dac.holding[ch]=data&4095;dac.fresh[ch]=true;if(!(dac.control&(4<<(ch*16))))dacConvert(ch,env.now(),false);};
      if([8,12,16,20,24,28].includes(off)){const ch=off>=20?1:0,format=(off-(ch?20:8))/4;set(ch,format===0?v:format===1?v>>>4:(v&255)<<4);}
      else if([32,36,40].includes(off)){set(0,off===32?v:off===36?v>>>4:(v&255)<<4);set(1,off===32?v>>>16:off===36?v>>>20:((v>>>8)&255)<<4);}
    }
    class DMA {
      constructor(number){this.number=number;this.base=f4?(number===1?0x40026000:0x40026400):0x40020000;this.flags=[0,0];
        this.channels=Array.from({length:f4?8:7},(_,index)=>({index,regs:f4?{0:0,4:0,8:0,12:0,16:0,20:0x21}:{0:0,4:0,8:0,12:0},initial:0,remaining:0,pointer:0,memory:0,next:Infinity}));}
      on(){return env.enabled('ahb',f4?20+this.number:0);}
      irq(c){const flags=this.flagBits(c),cr=c.regs[0];
        if(f4){if((flags&32)&&(cr&16)||(flags&16)&&(cr&8)||(flags&8)&&(cr&4)||(flags&4)&&(cr&2)||(flags&1)&&(c.regs[20]&128))env.irq((this.number===1?[27,28,29,30,31,32,33,63]:[72,73,74,75,76,84,85,86])[c.index]);}
        else if((flags&2)&&(cr&2)||(flags&4)&&(cr&4)||(flags&8)&&(cr&8))env.irq(27+c.index);
      }
      shift(c){return f4?[0,6,16,22][c.index&3]:c.index*4;}
      flagBits(c){return (this.flags[f4?(c.index>>2):0]>>>this.shift(c))&(f4?63:15);}
      flag(c,type){const bit=f4?({tc:32,ht:16,te:8}[type]):({tc:3,ht:5,te:9}[type]);this.flags[f4?(c.index>>2):0]|=bit<<this.shift(c);this.irq(c);}
      begin(c){const r=c.regs;c.initial=c.remaining=r[4]&65535;c.pointer=r[8];c.memory=f4&&r[0]&0x80000?r[16]:r[12];
        c.next=(r[0]&(f4?0xc0:0x4000))===(f4?0x80:0x4000)?env.now()+2/env.frequency('ahb'):Infinity;
        if(!c.initial){r[0]&=~1;c.next=Infinity;}}
      transfer(c){if(!this.on()||!(c.regs[0]&1)||!c.remaining)return;
        const r=c.regs,cr=r[0],direction=f4?(cr>>6)&3:(cr&16)?1:0,pSize=1<<((cr>>(f4?11:8))&3),mSize=1<<((cr>>(f4?13:10))&3);
        if(pSize>4||mSize>4||direction===3){this.fail(c);return;}
        const tx=direction===1,source=tx?c.memory:c.pointer,dest=tx?c.pointer:c.memory,sourceSize=tx?mSize:pSize,destSize=tx?pSize:mSize;
        try{
          if(f4&&([source,dest].some(a=>a>=0x10000000&&a<0x10010000)))throw new Error('DMA cannot access CCM');
          if((source&(sourceSize-1))||(dest&(destSize-1)))throw new Error('DMA misaligned transfer');
          const value=env.readMemory(source,sourceSize);env.writeMemory(dest,value,destSize);
        }catch(error){this.fail(c);return;}
        if(cr&(f4?0x200:0x40))c.pointer=(c.pointer+pSize)>>>0;
        if(cr&(f4?0x400:0x80))c.memory=(c.memory+mSize)>>>0;
        c.remaining--;r[4]=c.remaining;
        if(c.remaining===Math.floor(c.initial/2))this.flag(c,'ht');
        if(!c.remaining){this.flag(c,'tc');
          if(cr&(f4?0x100:0x20)||f4&&(cr&0x40000)){if(f4&&(cr&0x40000))r[0]^=0x80000;
            c.remaining=r[4]=c.initial;c.pointer=r[8];c.memory=f4&&(r[0]&0x80000)?r[16]:r[12];}
          else{r[0]&=~1;c.next=Infinity;}}
      }
      fail(c){this.flag(c,'te');c.regs[0]&=~1;c.next=Infinity;}
      request(name,direction){const mapping=(f4?f4Requests:f1Requests)[name+'_'+direction]||[];
        for(const c of this.channels){const r=c.regs;if(!(r[0]&1)||!this.on())continue;
          const dir=f4?(r[0]>>6)&3:(r[0]&16)?1:0;if(['tx','rx'].includes(direction)&&dir!==(direction==='tx'?1:0))continue;
          if(f4?!mapping.some(m=>m[0]===this.number&&m[1]===c.index&&m[2]===(r[0]>>>25)):!mapping.includes(c.index+1))continue;
          this.transfer(c);
        }}
      read(off){if(off<(f4?8:4))return this.flags[off>>2]>>>0;
        const start=f4?0x10:8,stride=f4?24:20,index=Math.floor((off-start)/stride),reg=(off-start)%stride;
        return this.channels[index]?.regs[reg]??0;}
      write(off,value,mask){if(off===(f4?8:4)||f4&&off===12){const index=f4?(off-8)>>2:0;this.flags[index]&=~(value&mask);return;}
        const start=f4?0x10:8,stride=f4?24:20,index=Math.floor((off-start)/stride),reg=(off-start)%stride,c=this.channels[index];if(!c)return;
        const old=c.regs[reg]??0;let v=merge(old,value,mask);
        if(reg===4)v&=65535;
        c.regs[reg]=v;
        if(reg===0){if((v&1)&&!(old&1))this.begin(c);if(!(v&1))c.next=Infinity;this.irq(c);}
      }
      advance(time){for(const c of this.channels){let count=0;while(c.next<=time+1e-15&&(c.regs[0]&1)){
          if(++count>100000)throw new Error('DMA transfer budget exceeded');const when=c.next;this.transfer(c);if(c.regs[0]&1)c.next=when+2/env.frequency('ahb');}}
      }
    }
    class ADC {
      constructor(index){this.index=index;this.name='ADC'+(index+1);this.base=(f4?0x40012000:0x40012400)+index*(f4?0x100:0x400);
        this.r={0:0,4:0,8:0,12:0,16:0,20:0,24:0,28:0,32:0,36:0xfff,40:0,44:0,48:0,52:0,56:0,60:0,64:0,68:0,72:0,76:0};
        this.next=Infinity;this.calibration=Infinity;this.job=null;this.resume=null;this.disc=0;}
      on(){return env.enabled('apb2',f4?8+this.index:9+this.index)&&!!(this.r[8]&1);}
      bits(){return f4?[12,10,8,6][(this.r[4]>>>24)&3]:12;}
      sequence(injected){const length=injected?((this.r[56]>>>20)&3)+1:(this.r[4]&0x100)?((this.r[44]>>>20)&15)+1:1,result=[];
        for(let i=0;i<length;i++){if(injected)result.push((this.r[56]>>>((4-length+i)*5))&31);
          else result.push((this.r[i<6?52:i<12?48:44]>>>((i%6)*5))&31);}return result;}
      channelVoltage(channel){if(channel<16){const pin=this.index===2&&channel>=4&&channel<=9?['PF6','PF7','PF8','PF9','PF10','PF3'][channel-4]
          :this.index===2&&channel>=14?['PF4','PF5'][channel-14]:channel<8?'PA'+channel:channel<10?'PB'+(channel-8):'PC'+(channel-10);return env.voltage(pin);}
        if(channel===16)return f4?.76:1.43;if(channel===17)return f4?1.21:1.2;if(f4&&channel===18)return env.voltage('VBAT')/4;
        throw new Error(this.name+' invalid ADC channel '+channel);}
      delay(channel){const field=channel<10?(this.r[16]>>>(channel*3))&7:(this.r[12]>>>((channel-10)*3))&7;
        const cycles=(f4?[3,15,28,56,84,112,144,480]:[1.5,7.5,13.5,28.5,41.5,55.5,71.5,239.5])[field]+(f4?this.bits():12.5);
        return cycles/env.adcFrequency(common[4]);}
      begin(injected,time){if(!this.on())return;
        if(this.job){if(!injected||this.job.injected)return;this.resume={...this.job,remaining:this.next-time};}
        const sequence=this.sequence(injected),start=injected?0:this.disc;
        this.job={injected,sequence,index:start};this.r[0]|=injected?8:16;
        this.r[8]&=~(f4?(injected?0x400000:0x40000000):(injected?0x200000:0x400000));
        this.next=time+this.delay(sequence[start]);
        if(this.index===0){const mode=f4?common[4]&31:(this.r[4]>>>16)&15,baseMode=mode&15;
          const simultaneous=f4?(injected?[1,5].includes(baseMode):[1,2,6].includes(baseMode)):(injected?[1,2,3,5].includes(mode):[1,2,4,6].includes(mode));
          if(simultaneous)for(let i=1;i<(f4&&mode>=16?3:2)&&i<adcs.length;i++)adcs[i].begin(injected,time);
          const interleaved=f4?baseMode===7:[7,8].includes(mode);
          if(!injected&&interleaved)for(let i=1;i<(f4&&mode>=16?3:2)&&i<adcs.length;i++){adcs[i].begin(false,time);if(adcs[i].job)adcs[i].next+=i*((f4?((common[4]>>>8)&15)+5:7)/env.adcFrequency(common[4]));}
        }
      }
      flags(){const sr=this.r[0],cr=this.r[4];if((sr&2)&&(cr&32)||(sr&4)&&(cr&128)||(sr&1)&&(cr&64)||f4&&(sr&32)&&(cr&0x4000000))env.irq(34);}
      complete(time){const job=this.job,channel=job.sequence[job.index],bits=this.bits(),reference=env.referenceVoltage(),voltage=this.channelVoltage(channel);
        let value=reference>0?Math.round(Math.min(1,Math.max(0,voltage/reference))*(2**bits-1)):0;
        const injected=job.injected,watch=!!(this.r[4]&(injected?0x400000:0x800000));
        if(watch&&(!(this.r[4]&512)||(this.r[4]&31)===channel)&&(value<this.r[40]||value>this.r[36]))this.r[0]|=1;
        if(injected){value=Math.max(0,value-(this.r[20+job.index*4]&0xfff));this.r[60+job.index*4]=(this.r[8]&0x800)?value<<(16-bits):value;}
        else{if(f4&&(this.r[0]&2))this.r[0]|=32;this.r[76]=(this.r[8]&0x800)?value<<(16-bits):value;}
        const last=++job.index===job.sequence.length;
        if(injected){if(last)this.r[0]|=4;}
        else if(!f4||last||(this.r[8]&0x400))this.r[0]|=2;
        if(!injected&&(this.r[8]&0x100))request(this.name,'rx');
        if(!injected&&this.index===1&&((f4?common[4]&31:(adcs[0].r[4]>>>16)&15))&&((f4?common[4]&0xc000:adcs[0].r[8]&0x100)))request('ADC1','rx');
        this.flags();
        if(last){this.job=null;this.next=Infinity;this.disc=0;
          if(injected&&this.resume){this.job=this.resume;this.resume=null;this.next=time+this.job.remaining;}
          else if(!injected&&(this.r[4]&0x400))this.begin(true,time);
          else if(!injected&&(this.r[8]&2))this.begin(false,time);
        }else if(!injected&&(this.r[4]&0x800)&&job.index%(((this.r[4]>>>13)&7)+1)===0){this.disc=job.index;this.job=null;this.next=Infinity;}
        else this.next=time+this.delay(job.sequence[job.index]);
      }
      advance(time){if(this.calibration<=time){this.r[8]&=~12;this.calibration=Infinity;}
        let count=0;while(this.job&&this.next<=time+1e-15){if(++count>100000)throw new Error('ADC conversion budget exceeded');this.complete(this.next);}}
      trigger(name,time){const regular=f4?['TIM1_cc1','TIM1_cc2','TIM1_cc3','TIM2_cc2','TIM2_cc3','TIM2_cc4','TIM2_trgo','TIM3_cc1','TIM3_trgo','TIM4_cc4','TIM5_cc1','TIM5_cc2','TIM5_cc3','TIM8_cc1','TIM8_trgo','EXTI11']
          :['TIM1_cc1','TIM1_cc2','TIM1_cc3','TIM2_cc2','TIM3_trgo','TIM4_cc4','EXTI11','software'];
        const injected=f4?['TIM1_cc4','TIM1_trgo','TIM2_cc1','TIM2_trgo','TIM3_cc2','TIM3_cc4','TIM4_cc1','TIM4_cc2','TIM4_cc3','TIM4_trgo','TIM5_cc4','TIM5_trgo','TIM8_cc2','TIM8_cc3','TIM8_cc4','EXTI15']
          :['TIM1_trgo','TIM1_cc4','TIM2_trgo','TIM2_cc1','TIM3_cc4','TIM4_trgo','EXTI15','software'];
        if((this.r[8]&(f4?0x30000000:0x100000))&&regular[(this.r[8]>>>(f4?24:17))&(f4?15:7)]===name)this.begin(false,time);
        if((this.r[8]&(f4?0x300000:0x8000))&&injected[(this.r[8]>>>(f4?16:12))&(f4?15:7)]===name)this.begin(true,time);
      }
      read(off){let value=this.r[off]??0;if(!f4&&off===76&&this.index===0&&((this.r[4]>>>16)&15))value=(adcs[1].r[76]<<16)|(value&65535);
        if(off===76)this.r[0]&=~(f4?34:2);if(off>=60&&off<=72)this.r[0]&=~4;return value;}
      write(off,value,mask,time){const old=this.r[off]??0;
        if(off===0){this.r[0]&=value|~mask;return;}
        this.r[off]=merge(old,value,mask);
        if(off===8){if(!f4&&(value&12)){this.calibration=time+8/env.adcFrequency(common[4]);return;}
          if(!(this.r[8]&1)){this.job=this.resume=null;this.next=Infinity;}
          else if(value&(f4?0x40000000:0x400000))this.begin(false,time);
          else if(value&(f4?0x400000:0x200000))this.begin(true,time);
          else if(!f4&&(old&1)&&(value&mask&1)&&!(value&0x100000))this.begin(false,time);
        }this.flags();}
    }
    controllers.push(new DMA(1));if(f4)controllers.push(new DMA(2));
    for(let i=0;i<(f4?3:2);i++)adcs.push(new ADC(i));
    function request(name,dir){queue.push([name,dir]);if(busy)return;busy=true;
      try{let count=0;while(queue.length){if(++count>100000)throw new Error('DMA request budget exceeded');const [n,d]=queue.shift();for(const controller of controllers)controller.request(n,d);}}
      finally{busy=false;}}
    const dmaPages=new Map(controllers.map((d,i)=>[d.base>>>8,i])),adcPages=new Map(adcs.map((a,i)=>[a.base>>>8,i]));
    const dmaAt=address=>{const i=dmaPages.get(address>>>8),d=controllers[i];return d&&address<d.base+(f4?0xd0:0x94)?d:null;};
    const adcAt=address=>{const i=adcPages.get(address>>>8),a=adcs[i];return a&&address<=a.base+76?a:null;};
    return {controllers,adcs,request,
      reset(bus,mask){
        if(bus==='ahb'&&f4)for(let i=0;i<controllers.length;i++)if(mask&(1<<(21+i)))controllers[i]=new DMA(i+1);
        if(bus==='apb2'){
          for(let i=0;i<adcs.length;i++)if(mask&(1<<(f4?8:9+i)))adcs[i]=new ADC(i);
          if(f4&&(mask&256))common={0:0,4:0,8:0};
        }
        if(f4&&bus==='apb1'&&(mask&(1<<29))){dac.control=dac.status=0;dac.holding=[0,0];dac.output=[0,0];dac.pending=[null,null];dac.fresh=[false,false];
          dac.noise=0xaaa;dac.triangle=[0,0];dac.direction=[1,1];for(let ch=0;ch<2;ch++)dacPublish(ch,env.now());}
      },
      read(address){const d=dmaAt(address);if(d)return {value:d.on()?d.read(address-d.base):0};
        if(f4&&address>=0x40007400&&address<=0x40007434)return {value:env.enabled('apb1',29)?dacRead(address-0x40007400):0};
        if(f4&&address>=0x40012300&&address<=0x40012308){const off=address-0x40012300;return {value:off===0?adcs.reduce((v,a,i)=>v|a.r[0]<<(i*8),0):off===8?(adcs[1].r[76]<<16)|adcs[0].r[76]:common[off]};}
        const a=adcAt(address);return a?{value:env.enabled('apb2',f4?8+a.index:9+a.index)?a.read(address-a.base):0}:null;},
      write(address,value,mask){const d=dmaAt(address);if(d){if(d.on())d.write(address-d.base,value,mask);return true;}
        if(f4&&address>=0x40007400&&address<=0x40007434){if(env.enabled('apb1',29))dacWrite(address-0x40007400,value,mask);return true;}
        if(f4&&address>=0x40012300&&address<=0x40012308){const off=address-0x40012300;
          common[off]=merge(common[off]??0,value,mask);return true;}
        const a=adcAt(address);if(a){if(env.enabled('apb2',f4?8+a.index:9+a.index))a.write(address-a.base,value,mask,env.now());return true;}return false;},
      isDMAAddress:address=>!!dmaAt(address),
      advance(time){controllers.forEach(d=>d.advance(time));adcs.forEach(a=>a.advance(time));for(let ch=0;ch<2;ch++){const pending=dac.pending[ch];if(pending&&pending.time<=time+1e-15){dac.output[ch]=pending.value;dac.pending[ch]=null;dacPublish(ch,pending.time);}}},
      sample:time=>{if(f4)for(let ch=0;ch<2;ch++)dacPublish(ch,time);},trigger:(name,time)=>{adcs.forEach(a=>a.trigger(name,time));if(f4)dacTrigger(name,time);},
      next(){let time=Infinity;for(const d of controllers)for(const c of d.channels)if(c.next<time)time=c.next;
        for(const a of adcs){if(a.next<time)time=a.next;if(a.calibration<time)time=a.calibration;}
        for(const p of dac.pending)if(p&&p.time<time)time=p.time;return time;}};
  };
})(globalThis);
