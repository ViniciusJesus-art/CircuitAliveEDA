/* STM32 general, basic and advanced timers, driven by scheduled counter events.
 * SPDX-License-Identifier: GPL-3.0-or-later */
(function(global) {
  'use strict';
  const merge=(a,b,m)=>((a&~m)|(b&m))>>>0;
  global.createSTM32Timers=function(env) {
    const f4=env.f4,units=[];
    const descriptions=[['TIM1',f4?0x40010000:0x40012c00,'apb2',f4?0:11,16,f4?41:41,43,4,true],
      ['TIM2',0x40000000,'apb1',0,f4?32:16,44,44,4,false],['TIM3',0x40000400,'apb1',1,16,45,45,4,false],['TIM4',0x40000800,'apb1',2,16,46,46,4,false],
      ...(f4?[
        ['TIM5',0x40000c00,'apb1',3,32,66,66,4,false],['TIM6',0x40001000,'apb1',4,16,70,70,0,false],['TIM7',0x40001400,'apb1',5,16,71,71,0,false],
        ['TIM8',0x40010400,'apb2',1,16,60,62,4,true],['TIM9',0x40014000,'apb2',16,16,40,40,2,false],['TIM10',0x40014400,'apb2',17,16,41,41,1,false],
        ['TIM11',0x40014800,'apb2',18,16,42,42,1,false],['TIM12',0x40001800,'apb1',6,16,59,59,2,false],['TIM13',0x40001c00,'apb1',7,16,60,60,1,false],['TIM14',0x40002000,'apb1',8,16,61,61,1,false]]:[])];
    class Timer {
      constructor(description){[this.name,this.base,this.bus,this.gate,this.width,this.irqUpdate,this.irqCC,this.channels,this.advanced]=description;this.maximum=this.width===32?0xffffffff:65535;this.reset();}
      reset(){this.r={0:0,4:0,8:0,12:0,16:0,20:0,24:0,28:0,32:0,36:0,40:0,44:this.maximum,48:0,52:0,56:0,60:0,64:0,68:0,72:0,76:0,80:0};
        this.arr=this.maximum;this.psc=0;this.cc=[0,0,0,0];this.reference=[false,false,false,false];this.outputs=Array(8).fill(null);this.publishedReference=Array(4).fill(null);
        this.direction=false;this.fraction=0;this.last=env.now();this.repetition=0;this.captureCounts=[0,0,0,0];this.filters=Array(4).fill(null);this.previous=[false,false,false,false];
        this.outputQueue=[];this.triggerLevel=true;this.broken=false;this.burst=0;this.next=Infinity;}
      on(){return env.enabled(this.bus,this.gate);}
      center(){return (this.r[0]>>5)&3;}
      external(){return !!(this.r[8]&0x4000)||[1,2,3,7].includes(this.r[8]&7);}
      running(){return this.on()&&!!(this.r[0]&1)&&!this.external()&&((this.r[8]&7)!==5||this.triggerLevel);}
      hz(){const pclk=env.frequency(this.bus),hclk=env.frequency('ahb');return pclk*(pclk===hclk?1:2)/(this.psc+1);}
      mode(ch){return (this.r[ch<2?24:28]>>>((ch&1)*8+4))&7;}
      input(ch){return (this.r[ch<2?24:28]>>>((ch&1)*8))&3;}
      flags(){const active=this.r[16]&this.r[12];if(active&1)env.irq(this.irqUpdate);
        if(active&0x1e)env.irq(this.irqCC);if(active&64)env.irq(this.advanced?(this.name==='TIM1'?42:61):this.irqUpdate);
        if(active&128)env.irq(this.advanced?(this.name==='TIM1'?40:59):this.irqUpdate);}
      event(kind,time){const bit=kind==='up'?1:1<<(Number(kind.slice(2)));
        this.r[16]|=bit;this.flags();if(this.r[12]&(bit<<8))env.dma(this.name,kind);
        if(kind!=='up')env.trigger(this.name+'_'+kind,time);
        const mms=(this.r[4]>>4)&7;if((kind==='up'&&mms===2)||(kind==='cc1'&&mms===3))this.trgo(time);
      }
      trgo(time){env.trigger(this.name+'_trgo',time);trigger(this.name,time);}
      update(time,software=false){
        this.psc=this.r[40]&65535;this.arr=this.r[44]>>>0;for(let ch=0;ch<this.channels;ch++)if(this.r[ch<2?24:28]&(8<<((ch&1)*8)))this.cc[ch]=this.r[52+ch*4];
        if(this.advanced&&this.repetition>0&&!software){this.repetition--;return;}this.repetition=this.r[48]&255;
        if(!(this.r[0]&2)&&(!software||!(this.r[0]&4)))this.event('up',time);
        if(!software&&(this.r[0]&8))this.r[0]&=~1;
        if(this.advanced&&(this.r[68]&0x4000)&&!this.broken)this.r[68]|=0x8000;
      }
      deadTime(){const value=this.r[68]&255,cycles=value<128?value:value<192?(64+(value&63))*2:value<224?(32+(value&31))*8:(32+(value&31))*16;
        return cycles*[1,2,4,4][(this.r[0]>>8)&3]/(env.frequency(this.bus)*(env.frequency(this.bus)===env.frequency('ahb')?1:2));}
      output(index,drive,time){if(this.outputs[index]===drive)return;this.outputs[index]=drive;env.drive(this.name,'ch'+((index>>1)+1)+(index&1?'n':''),drive,time);}
      publish(time,force=true){for(let ch=0;ch<this.channels;ch++){
          if(this.input(ch)){this.output(ch*2,0,time);this.output(ch*2+1,0,time);continue;}
          const mode=this.mode(ch),count=this.r[36],cc=this.cc[ch],previous=this.reference[ch];let value=previous;
          if(mode===4)value=false;if(mode===5)value=true;if(mode>=6){value=this.direction?count<=cc:count<cc;if(mode===7)value=!value;}
          this.reference[ch]=value;
          if(previous!==value&&((this.r[4]>>4)&7)===4+ch)this.trgo(time);
          // Counter events only affect the pads whose reference changed.
          // Configuration, RCC and break writes force publication separately;
          // advanced updates also force it because AOE can change MOE.
          if(!force&&this.publishedReference[ch]===value)continue;
          this.publishedReference[ch]=value;
          const gated=this.advanced&&(!(this.r[68]&0x8000)||this.broken),ccer=this.r[32]>>>(ch*4),dead=this.advanced?this.deadTime():0;
          const generation=(this.generations??=Array(4).fill(0));if(previous!==value)generation[ch]++;
          for(let complement=0;complement<2;complement++){const index=ch*2+complement,enabled=!!(ccer&(complement?4:1))&&(!complement||this.advanced&&ch<3);
            let logical=complement?!value:value,drive;
            if(!this.on()||!enabled)drive=0;
            else if(gated)drive=(this.r[68]&0x400)?(((this.r[4]>>(8+ch*2+complement))&1)?2:1):0;
            else drive=(logical!==!!(ccer&(complement?8:2)))?2:1;
            if(dead&&logical&&previous!==value&&!gated&&enabled){this.output(index,(ccer&(complement?8:2))?2:1,time);
              this.outputQueue.push({time:time+dead,index,drive,generation:generation[ch]});}
            else this.output(index,drive,time);
          }
        }}
      distance(){const count=this.r[36],arr=this.arr;let distance=this.direction?(this.center()?Math.max(1,count):count+1):this.center()?Math.max(1,arr-count):Math.max(1,arr+1-count);
        for(let ch=0;ch<this.channels;ch++){if(this.input(ch))continue;const cc=this.cc[ch];
          const d=this.direction?count-cc:cc-count;if(d>0&&d<distance)distance=d;}
        return distance;
      }
      ticks(ticks,time,edge){
        if(this.direction)this.r[36]-=ticks;else this.r[36]+=ticks;
        let update=false;
        if(this.center()){
          if(this.r[36]>=this.arr&&!this.direction){this.r[36]=this.arr;this.direction=true;update=true;}
          else if(this.r[36]<=0&&this.direction){this.r[36]=0;this.direction=false;update=true;}
        }else if(this.r[36]>this.arr){this.r[36]=0;update=true;}else if(this.r[36]<0){this.r[36]=this.arr;update=true;}
        if(update)this.update(time);
        if(edge)for(let ch=0;ch<this.channels;ch++)if(!this.input(ch)&&this.r[36]===this.cc[ch]){
          const mode=this.mode(ch);if(mode===1)this.reference[ch]=true;if(mode===2)this.reference[ch]=false;if(mode===3)this.reference[ch]=!this.reference[ch];
          const center=this.center();if(!center||center===3||center===1&&this.direction||center===2&&!this.direction)this.event('cc'+(ch+1),time);
        }
        // A partial counter advance stops strictly before the next compare or
        // rollover. No output reference changes inside that interval; writes
        // already publish configuration changes at their own timestamp.
        if(edge||update)this.publish(time,!!env.options?.eagerPeripherals||this.advanced&&update);
      }
      advance(time){let guard=0;
        while(this.running()&&this.last<time-1e-15){if(++guard>100000)throw new Error(this.name+' event budget exceeded');
          const hz=this.hz(),available=(time-this.last)*hz+this.fraction,whole=Math.floor(available+1e-8),distance=this.distance();
          if(whole<distance){if(whole)this.ticks(whole,time,false);this.fraction=available-whole;this.last=time;break;}
          const when=this.last+(distance-this.fraction)/hz;this.last=when;this.fraction=0;this.ticks(distance,when,true);
        }
        if(!this.running())this.last=time;
        for(let ch=0;ch<this.channels;ch++){const filter=this.filters[ch];if(filter&&filter.time<=time){this.filters[ch]=null;if(env.read(this.name,'ch'+(ch+1))===filter.value)this.capture(ch,filter.time);}}
        if(this.outputQueue.length){this.outputQueue.sort((a,b)=>a.time-b.time);while(this.outputQueue.length&&this.outputQueue[0].time<=time+1e-15){const edge=this.outputQueue.shift();if(this.generations?.[edge.index>>1]===edge.generation)this.output(edge.index,edge.drive,edge.time);}}
        this.schedule();
      }
      schedule(){this.next=this.running()?this.last+(this.distance()-this.fraction)/this.hz():Infinity;
        for(const edge of this.outputQueue)this.next=Math.min(this.next,edge.time);for(const f of this.filters)if(f)this.next=Math.min(this.next,f.time);}
      capture(ch,time){const field=(this.r[ch<2?24:28]>>>((ch&1)*8)),prescale=1<<((field>>2)&3);
        if(++this.captureCounts[ch]%prescale)return;const flag=1<<(ch+1);if(this.r[16]&flag)this.r[16]|=1<<(ch+9);
        this.r[52+ch*4]=this.r[36]>>>0;this.event('cc'+(ch+1),time);
      }
      sample(time){if(!this.on())return;const old=this.previous.slice(),values=Array.from({length:4},(_,ch)=>!!env.read(this.name,'ch'+(ch+1)));
        for(let ch=0;ch<this.channels;ch++){const select=this.input(ch);if(!select)continue;const source=select===2?(ch^1):ch,after=values[source],before=old[source];
          if(before===after||!(this.r[32]&(1<<(ch*4))))continue;
          const polarity=(this.r[32]>>>(ch*4+1))&1,both=polarity&&!!(this.r[32]&(8<<(ch*4)));if(!both&&after===!!polarity)continue;
          const field=(this.r[ch<2?24:28]>>>((ch&1)*8+4))&15;
          if(field){const samples=[0,2,4,8,6,8,6,8,6,8,5,6,8,5,6,8][field],div=[1,1,1,1,2,2,4,4,8,8,16,16,16,32,32,32][field];
            this.filters[ch]={value:after,time:time+samples*div/(this.hz()*(this.psc+1))};}
          else this.capture(ch,time);
        }
        const sms=this.r[8]&7;
        if([1,2,3].includes(sms)&&values.slice(0,2).some((v,i)=>v!==old[i])){
          const before=(+old[0]<<1)|+old[1],after=(+values[0]<<1)|+values[1],delta=[0,1,-1,0,-1,0,0,1,1,0,0,-1,0,-1,1,0][before*4+after];
          if(delta&&(sms===3||sms===1&&old[1]!==values[1]||sms===2&&old[0]!==values[0])){this.direction=delta<0;this.ticks(1,time,true);}}
        const ts=(this.r[8]>>4)&7;if(ts===5&&old[0]!==values[0]||ts===6&&old[1]!==values[1]){
          const value=values[ts===5?0:1];this.triggerLevel=value;if(value)this.trigger(time);}
        const etr=!!env.read(this.name,'etr'),etrPol=!!(this.r[8]&0x8000);
        if(this.lastETR!==undefined&&etr!==this.lastETR&&etr!==etrPol){if(this.r[8]&0x4000)this.ticks(1,time,true);else if(ts===7)this.trigger(time);}this.lastETR=etr;
        this.previous=values;
        if(this.advanced&&(this.r[68]&0x1000)){const broken=!!env.read(this.name,'bkin')===!!(this.r[68]&0x2000);
          if(broken&&!this.broken){this.outputQueue=[];this.r[68]&=~0x8000;this.r[16]|=128;this.flags();}this.broken=broken;this.publish(time);}
        this.schedule();
      }
      trigger(time){this.r[16]|=64;this.flags();const sms=this.r[8]&7;
        if(sms===4){this.r[36]=0;this.fraction=0;this.update(time,true);}if(sms===6)this.r[0]|=1;if(sms===7)this.ticks(1,time,true);this.schedule();}
      read(off){if(off===36)return this.r[36]>>>0;if(off>=52&&off<=64&&this.input((off-52)>>2))this.r[16]&=~(1<<(((off-52)>>2)+1));
        if(off===0)return (this.r[0]&~16)|(this.direction?16:0);if(off===76)return this.r[76];return this.r[off]??0;}
      write(off,value,mask,time){const old=this.r[off]??0,v=merge(old,value,mask);this.last=time;
        if(off===16){this.r[16]&=value|~mask;return;}
        if(off===20){if(value&1){this.fraction=0;this.r[36]=this.direction?this.r[44]:0;this.update(time,true);if(((this.r[4]>>4)&7)===0)this.trgo(time);}
          for(let ch=0;ch<this.channels;ch++)if(value&(2<<ch)){if(this.input(ch))this.capture(ch,time);else this.event('cc'+(ch+1),time);}
          if(value&128){this.r[16]|=128;this.r[68]&=~0x8000;}this.publish(time);this.schedule();return;}
        if(off===76){const index=((this.r[72]&31)+this.burst)*4;this.burst=(this.burst+1)%(((this.r[72]>>8)&31)+1);
          if(index===76||index>72)throw new Error('Invalid timer DMA burst register');this.write(index,value,mask,time);return;}
        this.r[off]=v;
        if(off===32||off===68)this.outputQueue=[];
        if(off===0&&!this.center())this.direction=!!(v&16);
        if(off===36){this.r[36]=(v&this.maximum)>>>0;this.fraction=0;}
        if(off===44){this.r[44]=(v&this.maximum)>>>0;if(!(this.r[0]&128))this.arr=this.r[44];}
        if(off>=52&&off<=64){const ch=(off-52)>>2;this.r[off]=(v&this.maximum)>>>0;if(!(this.r[ch<2?24:28]&(8<<((ch&1)*8))))this.cc[ch]=this.r[off];}
        if(off===4&&((v>>4)&7)===1&&(this.r[0]&1))this.trgo(time);
        this.flags();this.publish(time);this.schedule();
      }
    }
    descriptions.forEach(d=>units.push(new Timer(d)));
    const itr={TIM1:['TIM5','TIM2','TIM3','TIM4'],TIM2:['TIM1','TIM8','TIM3','TIM4'],TIM3:['TIM1','TIM2','TIM5','TIM4'],TIM4:['TIM1','TIM2','TIM3','TIM8'],TIM5:['TIM2','TIM3','TIM4','TIM8'],TIM8:['TIM1','TIM2','TIM4','TIM5']};
    function trigger(name,time){for(const t of units){const ts=(t.r[8]>>4)&7;if(ts<4&&(t.r[8]&7)&&itr[t.name]?.[ts]===name)t.trigger(time);}}
    const pages=new Map(units.map(t=>[t.base>>>8,t]));
    const deadlines=global.CircuitAliveSTM32.deadlines(units);
    const locate=a=>{const t=pages.get(a>>>8);return t&&a<t.base+0x54?t:null;};
    return {units,read(a){const t=locate(a);if(!t)return null;if(!t.on())return {value:0};t.advance(env.now());return {value:t.read(a-t.base)};},
      write(a,v,m,catchUp=true){const t=locate(a);if(!t)return false;if(t.on()){
        // A DMA callback inside advance() already operates on that event's
        // counter state; do not recursively advance the same timer from it.
        if(catchUp)t.advance(env.now());t.write(a-t.base,v,m,env.now());}return true;},
      advance:(time,dueOnly=false)=>{if(dueOnly){deadlines.advance(time);return;}units.forEach(t=>{
        // Counter reads and configuration writes explicitly catch up the
        // selected timer. Other peripherals need only scheduled timer edges.
        if(dueOnly&&t.next>time+1e-15)return;
        // A stopped counter without queued/filter events only updates its epoch.
        if(!env.options?.eagerPeripherals&&t.next===Infinity)t.last=time;
        else t.advance(time);
      });},sample(time,changed){let sampled=false;for(const t of units){
        if(!t.on())continue;
        if(changed&&env.changed&&!t.external()&&!(t.r[8]&7)&&((t.r[8]>>4)&7)<5
            &&!t.cc.some((_,ch)=>t.input(ch))&&!(t.advanced&&(t.r[68]&0x1000))){
          // Output-only timers still remember pad history, so enabling capture
          // later does not manufacture an edge. A PWM output transition does
          // not itself require capture/filter/counter resampling.
          for(let ch=0;ch<4;ch++)if(env.changed(t.name,'ch'+(ch+1),changed))t.previous[ch]=!!env.read(t.name,'ch'+(ch+1));
          if(env.changed(t.name,'etr',changed))t.lastETR=!!env.read(t.name,'etr');
          continue;
        }
        if(changed)t.advance(env.now());t.sample(time);sampled=true;
      }return sampled;},next:deadlines.next,
      refresh(){units.forEach(t=>{t.last=env.now();t.publish(env.now());t.schedule();});},reset(bus,mask){units.forEach(t=>{if(t.bus===bus&&(mask&(1<<t.gate))){t.reset();t.publish(env.now());}});}};
  };
})(globalThis);
