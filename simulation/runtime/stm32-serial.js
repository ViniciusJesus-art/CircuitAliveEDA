/* STM32 USART, SPI and I2C register/electrical bridges.
 * SPDX-License-Identifier: GPL-3.0-or-later
 * No virtual peer is provided: receive data and acknowledgements come from pads.
 */
(function(global) {
  'use strict';
  const merge=(old,value,mask)=>((old&~mask)|(value&mask))>>>0;
  global.createSTM32Serial=function(env) {
    const f4=env.f4,units=[];
    class USART {
      constructor(name,base,bus,gate,irq){Object.assign(this,{name,base,bus,gate,irq});this.reset();}
      reset(){this.r={0:0xc0,4:0,8:0,12:0,16:0,20:0,24:0};this.tx=null;this.holding=null;this.rx=null;this.next=Infinity;this.srRead=false;this.lastRX=true;this.lastCTS=false;this.receiver=false;this.idleAt=Infinity;this.ckNext=Infinity;this.ckEdges=[];this.ck=false;this.lowSince=Infinity;this.linAt=Infinity;}
      on(){return env.enabled(this.bus,this.gate)&&!!(this.r[12]&0x2000);}
      period(){const brr=this.r[8],over=!!(this.r[12]&0x8000),div=over?((brr&0xfff0)>>1)+(brr&7):brr;return div/env.frequency(this.bus);}
      format(){return {bits:this.r[12]&0x1000?9:8,parity:!!(this.r[12]&0x400),odd:!!(this.r[12]&0x200),stops:[1,.5,2,1.5][(this.r[16]>>12)&3]};}
      line(v,time){env.drive(this.name,'tx',v?2:1,time);}
      flags(){const sr=this.r[0],cr=this.r[12];
        if(this.on()&&((sr&0x80)&&(cr&0x80)||(sr&0x40)&&(cr&0x40)||(sr&0x20)&&(cr&0x20)||(sr&0x10)&&(cr&0x10)||(sr&1)&&(cr&0x100)||(sr&14)&&(this.r[20]&1)||(sr&512)&&(this.r[20]&1024)||(sr&256)&&(this.r[16]&64)))env.irq(this.irq);
        if(this.on()&&(this.r[20]&256))env.drive(this.name,'rts',sr&32?2:1,env.now());
        if(this.on()&&(sr&0x80)&&(this.r[20]&0x80))env.dma(this.name,'tx');
        if(this.on()&&(sr&0x20)&&(this.r[20]&0x40))env.dma(this.name,'rx');
      }
      start(time){if(this.tx||this.holding===null||!this.on()||!(this.r[12]&8))return;
        if((this.r[20]&512)&&env.read(this.name,'cts'))return;
        const p=this.period();if(!(p>0))throw new Error(this.name+' requires a nonzero baud divider');
        const format=this.format(),count=format.bits-(format.parity?1:0),value=this.holding,frame=[0];let parity=0;
        for(let i=0;i<count;i++){const bit=(value>>i)&1;frame.push(bit);parity^=bit;}
        if(format.parity)frame.push(parity^(format.odd?1:0));frame.push(1);
        const sendingBreak=!!(this.r[12]&1);
        if(sendingBreak){frame.splice(0,frame.length,...Array((this.r[16]&0x4000)?13:format.bits+1).fill(0),1);this.r[12]&=~1;}
        this.holding=null;this.r[0]|=0x80;this.r[0]&=~0x40;
        this.tx={frame,index:0,next:time+p,period:p,stops:format.stops};this.line(0,time);
        if((this.r[16]&2048)&&!sendingBreak){this.ck=!!(this.r[16]&1024);env.drive(this.name,'ck',this.ck?2:1,time);
          const pulses=format.bits-((this.r[16]&256)?0:1),phase=(this.r[16]&512)?0:.5;
          for(let i=0;i<pulses;i++){this.ckEdges.push({time:time+p*(1+i+phase),value:!this.ck});this.ckEdges.push({time:time+p*(1.5+i+phase),value:this.ck});}
          this.ckNext=this.ckEdges[0]?.time??Infinity;}
        this.flags();
      }
      update(time){if(!this.on()){this.tx=this.rx=null;this.receiver=false;this.idleAt=this.ckNext=this.linAt=Infinity;this.ckEdges=[];env.drive(this.name,'tx',0,time);env.drive(this.name,'rts',0,time);env.drive(this.name,'ck',0,time);this.next=Infinity;return;}
        if(!(this.r[20]&256))env.drive(this.name,'rts',0,time);
        if(!(this.r[16]&2048)){this.ckEdges=[];this.ckNext=Infinity;env.drive(this.name,'ck',0,time);}
        else if(!this.tx)env.drive(this.name,'ck',(this.r[16]&1024)?2:1,time);
        const receiver=!!(this.r[12]&4),format=this.format();
        if(receiver&&!this.receiver&&this.period()>0)this.idleAt=time+this.period()*(1+format.bits+format.stops);
        if(!receiver){this.rx=null;this.idleAt=Infinity;}this.receiver=receiver;
        if(this.r[12]&8){if(!this.tx)this.line(1,time);this.start(time);}else env.drive(this.name,'tx',0,time);
        this.flags();this.schedule();
      }
      schedule(){this.next=Math.min(this.tx?this.tx.next:Infinity,this.rx?this.rx.next:Infinity,this.idleAt,this.ckNext,this.linAt);}
      advance(time){
        // RCC/configuration writes already release disabled outputs in update().
        // Do not republish every unused UART on every CPU instruction.
        if(!this.on())return;
        let guard=0;
        while(this.tx&&this.tx.next<=time+1e-15){if(++guard>100000)throw new Error('USART transition budget exceeded');
          const tx=this.tx,when=tx.next;
          if(++tx.index<tx.frame.length){this.line(tx.frame[tx.index],when);tx.next=when+tx.period*(tx.index===tx.frame.length-1?tx.stops:1);}
          else{this.tx=null;if(this.holding!==null)this.start(when);else this.r[0]|=0x40;this.flags();}
        }
        while(this.ckNext<=time+1e-15){if(++guard>100000)throw new Error('USART clock budget exceeded');
          const edge=this.ckEdges.shift();env.drive(this.name,'ck',edge.value?2:1,edge.time);this.ckNext=this.ckEdges[0]?.time??Infinity;}
        if(this.linAt<=time+1e-15){this.r[0]|=256;this.linAt=Infinity;this.flags();}
        while(this.rx&&this.rx.next<=time+1e-15){
          const rx=this.rx,when=rx.next,bit=env.read(this.name,(this.r[20]&8)?'tx':'rx');
          if(rx.index===-1){if(bit){this.rx=null;break;}rx.index=0;}
          else if(rx.index<rx.count){if(bit)rx.value|=1<<rx.index;rx.parity^=+bit;rx.index++;}
          else if(rx.format.parity&&rx.index===rx.count){if((rx.parity^(rx.format.odd?1:0))!==+bit)rx.errors|=1;rx.index++;}
          else{if(!bit)rx.errors|=2;if(this.r[0]&0x20)this.r[0]|=8;else{this.r[4]=rx.value;this.r[0]|=0x20|rx.errors;}
            this.rx=null;this.idleAt=when+rx.period*(rx.format.stops-.5+1+rx.format.bits+rx.format.stops);this.flags();break;}
          if(this.rx)rx.next=when+rx.period;
        }
        if(this.idleAt<=time+1e-15){this.idleAt=Infinity;if(!this.rx&&env.read(this.name,(this.r[20]&8)?'tx':'rx')){this.r[0]|=16;this.flags();}}
        this.schedule();
      }
      sample(time){const bit=env.read(this.name,(this.r[20]&8)?'tx':'rx');
        if(this.on()&&(this.r[16]&0x4000)){if(this.lastRX&&!bit){this.lowSince=time;this.linAt=time+this.period()*((this.r[16]&32)?11:10);}else if(bit)this.linAt=Infinity;}
        if(this.on()&&(this.r[20]&512)){
          const cts=env.read(this.name,'cts');if(cts!==this.lastCTS){this.lastCTS=cts;this.r[0]|=512;}
          if(!cts)this.start(time);this.flags();
        }
        if(this.on()&&(this.r[12]&4)&&!this.rx&&this.lastRX&&!bit){const period=this.period(),format=this.format();
          if(period>0){this.idleAt=Infinity;this.rx={value:0,index:-1,count:format.bits-(format.parity?1:0),parity:0,errors:0,format,period,next:time+period/2};}}
        this.lastRX=bit;this.schedule();
      }
      read(off){if(off===0){this.srRead=true;return this.r[0];}
        if(off===4){const value=this.r[4];this.r[0]&=~0x20;if(this.srRead)this.r[0]&=~0x1f;this.srRead=false;this.flags();return value;}
        return this.r[off]??0;}
      write(off,value,mask,time){
        if(off===0){this.r[0]&=value|~mask;return;}
        if(off===4){if(this.holding!==null)return;this.holding=value&mask&511;this.r[0]&=~0xc0;this.start(time);this.schedule();return;}
        const old=this.r[off]??0;this.r[off]=merge(old,value,mask);
        if(off===20&&(this.r[20]&512)&&!(old&512))this.lastCTS=env.read(this.name,'cts');
        if(off===12&&(value&1)&&this.on()){this.holding=0;this.start(time);}
        if(off===20&&(this.r[20]&0x26))throw new Error(this.name+' IrDA/smartcard mode is not implemented');
        this.update(time);
      }
    }
    class SPI {
      constructor(name,base,bus,gate,irq){Object.assign(this,{name,base,bus,gate,irq});this.reset();}
      reset(){this.r={0:0,4:0,8:2,12:0,16:7,20:0,24:0,28:0,32:2};this.engine=null;this.next=Infinity;this.overrunRead=false;this.rxRead=false;this.audio=null;this.audioHolding=null;}
      on(){return env.enabled(this.bus,this.gate)&&!!((this.r[28]&0x800)?this.r[28]&0x400:this.r[0]&64);}
      audioMaster(){return !!(this.r[28]&0x200);}
      audioInput(){return !!(this.r[28]&0x100);}
      audioHalf(){const div=(this.r[32]&255)*2+((this.r[32]>>>8)&1),slot=(this.r[28]&1)?32:16,clock=env.audioFrequency?.('i2s')??env.frequency(this.bus);
        return Math.max(4,div)/(2*clock)*((this.r[32]&512)?256/(slot*2):1);}
      audioOffset(){const cfg=this.r[28],format=(cfg>>>4)&3;return format===0?1:format===2?((cfg&1)?32:16)-[16,24,32,32][(cfg>>>1)&3]:0;}
      audioBit(){const a=this.audio,cfg=this.r[28],slot=(cfg&1)?32:16,offset=this.audioOffset();
        const position=(a.position+slot*2-offset)%(slot*2),within=position%slot,word=within&15,valid=within<[16,24,32,32][(cfg>>>1)&3];
        if(word===0&&valid){a.rx=0;a.rxActive=true;if(!this.audioInput()){if(this.audioHolding===null){a.tx=0;this.r[8]|=8;}else{a.tx=this.audioHolding;this.audioHolding=null;this.r[8]|=2;}}}
        if(!this.audioInput())env.drive(this.name,'mosi',valid&&((a.tx>>>(15-word))&1)?2:1,env.now());
        this.flags();}
      audioCapture(){const a=this.audio,cfg=this.r[28],slot=(cfg&1)?32:16,offset=this.audioOffset(),position=(a.position+slot*2-offset)%(slot*2),within=position%slot,word=within&15;
        if(this.audioInput()&&a.rxActive&&within<[16,24,32,32][(cfg>>>1)&3]){if(env.read(this.name,'mosi'))a.rx|=1<<(15-word);
          if(word===15||within===[16,24,32,32][(cfg>>>1)&3]-1){if(this.r[8]&1)this.r[8]|=64;else{this.r[12]=a.rx;this.r[8]|=1;}}}
        a.position=(a.position+1)%(slot*2);this.r[8]=(this.r[8]&~4)|(a.position>=slot?4:0);this.flags();}
      audioUpdate(time){if(!this.on()){this.audio=null;this.next=Infinity;for(const p of ['sck','mosi','nss'])env.drive(this.name,p,0,time);return;}
        if(this.audioInput())env.drive(this.name,'mosi',0,time);
        if(!this.audioMaster()){env.drive(this.name,'sck',0,time);env.drive(this.name,'nss',0,time);this.next=Infinity;}
        if(((this.r[28]>>>4)&3)===3)throw new Error(this.name+' I2S PCM framing is not implemented');
        if(!this.audio){this.audio={position:0,clock:!!(this.r[28]&8),rx:0,tx:0,last:false,ws:false,rxActive:false};this.audioBit();
          if(this.audioMaster()){env.drive(this.name,'sck',this.audio.clock?2:1,time);env.drive(this.name,'nss',1,time);this.next=time+this.audioHalf();}}
        this.flags();}
      audioAdvance(time){if(!this.audio||!this.audioMaster()||!this.on())return;let guard=0;
        while(this.next<=time+1e-15){if(++guard>100000)throw new Error('I2S event budget exceeded');const a=this.audio,when=this.next;a.clock=!a.clock;env.drive(this.name,'sck',a.clock?2:1,when);
          if(a.clock!==!!(this.r[28]&8))this.audioCapture();else{this.audioBit();const slot=(this.r[28]&1)?32:16;env.drive(this.name,'nss',a.position>=slot?2:1,when);}
          this.next=when+this.audioHalf();}}
      audioSample(){if(!this.audio||this.audioMaster()||!this.on())return;const a=this.audio,clock=!!env.read(this.name,'sck'),ws=!!env.read(this.name,'nss'),slot=(this.r[28]&1)?32:16;
        if(ws!==a.ws){a.position=ws?slot:0;a.ws=ws;}if(clock!==a.last){if(clock!==!!(this.r[28]&8))this.audioCapture();else this.audioBit();}a.last=clock;}
      flags(){if(!this.on())return;const sr=this.r[8],cr=this.r[4];
        if((sr&1)&&(cr&64)||(sr&2)&&(cr&128)||(sr&0x70)&&(cr&32))env.irq(this.irq);
        if((sr&1)&&(cr&1))env.dma(this.name,'rx');if((sr&2)&&(cr&2))env.dma(this.name,'tx');}
      update(time){
        if(this.r[28]&0x800){this.audioUpdate(time);return;}
        env.drive(this.name,'nss',env.enabled(this.bus,this.gate)&&(this.r[0]&4)&&(this.r[4]&4)?(this.r[0]&64?1:2):0,time);
        if(!this.on()){this.engine=null;this.next=Infinity;for(const role of ['sck','mosi','miso'])env.drive(this.name,role,0,time);return;}
        if(this.r[4]&16)throw new Error(this.name+' TI framing is not implemented');
        const cr=this.r[0],cfg={master:!!(cr&4),cpol:!!(cr&2),cpha:!!(cr&1),lsbFirst:!!(cr&128),bits:cr&0x800?16:8,
          halfPeriod:(2<<((cr>>3)&7))/env.frequency(this.bus)/2};
        if(!this.engine){this.engine=new global.CircuitAliveSerial.SPI({read:role=>{
            if(role==='nss'&&(this.r[0]&0x200))return !!(this.r[0]&0x100);
            if((this.r[0]&0x8000)&&['mosi','miso'].includes(role))role=(this.r[0]&4)?'mosi':'miso';return env.read(this.name,role);},
          drive:(role,drive,when)=>{if((this.r[0]&0x8000)&&['mosi','miso'].includes(role)){role=(this.r[0]&4)?'mosi':'miso';if(!(this.r[0]&0x4000))drive=0;}env.drive(this.name,role,drive,when);},complete:(value,when)=>{
            const crcWord=this.crcTransfer;this.crcTransfer=false;
            if(this.r[0]&0x2000){if(crcWord){if(value!==this.r[20])this.r[8]|=16;}else this.r[20]=this.crc(value,this.r[20]);}
            if(!crcWord){if(this.r[8]&1)this.r[8]|=64;else{this.r[12]=value;this.r[8]|=1;}}
            this.r[8]&=~128;this.r[8]|=2;
            if((this.r[0]&0x3000)===0x3000&&!crcWord){this.r[0]&=~0x1000;this.crcTransfer=true;this.engine.start(this.r[24],when);this.r[8]|=128;}
            else if((this.r[0]&4)&&((this.r[0]&0x400)||((this.r[0]&0xc000)===0x8000)))this.engine.start(0,when);
            this.flags();}}, {sck:'sck',mosi:'mosi',miso:'miso',ss:'nss'});
          this.engine.configure(cfg,time);
        }else this.engine.config=cfg;
        if(cfg.master&&((cr&0x400)||((cr&0xc000)===0x8000))&&!this.engine.busy)this.engine.start(0,time);
        this.flags();this.next=this.engine.next;
      }
      crc(value,seed){const bits=this.r[0]&0x800?16:8,mask=bits===16?65535:255;let crc=seed;
        for(let i=bits-1;i>=0;i--){const top=((crc>>>(bits-1))^(value>>>i))&1;crc=(crc<<1)&mask;if(top)crc^=this.r[16];}return crc;}
      sample(time){if(!this.on())return;
        if(this.r[28]&0x800){this.audioSample();return;}
        if(!this.engine)return;
        if((this.r[0]&4)&&!(this.r[0]&0x200)&&!(this.r[4]&4)&&!env.read(this.name,'nss')){this.r[8]|=32;this.r[0]&=~64;this.update(time);return;}
        this.engine.sample(time);this.flags();this.next=this.engine.next;}
      advance(time){if(this.r[28]&0x800){this.audioAdvance(time);return;}if(this.engine){this.engine.advance(time);this.next=this.engine.next;}}
      read(off){if(off===12){this.rxRead=true;this.r[8]&=~1;return this.r[12];}
        if(off===8){const value=this.r[8];if(this.rxRead)this.r[8]&=~64;this.rxRead=false;this.overrunRead=true;return value;}return this.r[off]??0;}
      write(off,value,mask,time){
        if(off===12){if(this.r[28]&0x800){this.audioHolding=value&mask&65535;this.r[8]&=~2;this.flags();return;}if(!this.on())return;if(this.engine.busy)return;this.r[8]=(this.r[8]&~2)|128;
          if(this.r[0]&0x2000)this.r[24]=this.crc(value&mask,this.r[24]);this.engine.start(value&mask,time);this.next=this.engine.next;return;}
        if(off===8){if(!(value&16))this.r[8]&=~16;return;}
        if(off===0&&this.overrunRead){this.r[8]&=~32;this.overrunRead=false;}
        const old=this.r[off]??0;this.r[off]=merge(old,value,mask);if(off===0&&((old^this.r[0])&0x2000)){this.r[20]=this.r[24]=0;}this.update(time);
      }
    }
    class I2C {
      constructor(name,base,bus,gate,irq,errorIrq){Object.assign(this,{name,base,bus,gate,irq,errorIrq});this.reset();}
      reset(){this.r={0:0,4:0,8:0,12:0,16:0,20:0,24:0,28:0,32:0,36:2};this.next=Infinity;this.srRead=false;this.master=false;this.address=false;this.reading=false;
        this.controller=new global.CircuitAliveSerial.I2CController({read:role=>env.read(this.name,role),drive:(role,drive,time)=>env.drive(this.name,role,drive,time)}, {scl:'scl',sda:'sda'});
        this.target=new global.CircuitAliveSerial.I2CTarget({read:role=>env.read(this.name,role),drive:(role,drive,time)=>{if(!this.master)env.drive(this.name,role,drive,time);},complete:(status,byte,time)=>this.targetStatus(status,byte,time)}, {scl:'scl',sda:'sda'});
      }
      on(){return env.enabled(this.bus,this.gate)&&!!(this.r[0]&1);}
      half(){const ccr=this.r[28],fast=!!(ccr&0x8000),div=ccr&4095;return Math.max(1,div)*(fast?(ccr&0x4000?12.5:1.5):1)/env.frequency(this.bus);}
      flags(){const sr=this.r[20],cr=this.r[4];if(!this.on())return;
        if((sr&0xff00)&&(cr&0x100))env.irq(this.errorIrq);
        if((cr&0x200)&&((sr&0x1f)||((cr&0x400)&&(sr&0xc0))))env.irq(this.irq);
        if(cr&0x800){if(sr&64)env.dma(this.name,'rx');if(sr&128)env.dma(this.name,'tx');}}
      targetConfig(time,clear=false){this.target.resume({address:(this.r[8]>>1)&127,...((this.r[8]&0x8000)?{address10:this.r[8]&1023}:{}),mask:0,byte:this.r[16],ack:!!(this.r[0]&0x400),generalCall:!!(this.r[0]&0x40)},time,clear);}
      targetStatus(status,byte,time){
        if(status===0x60||status===0x70||status===0xa8){this.r[20]|=2;this.r[24]=(status===0xa8?4:0)|2;this.reading=status===0xa8;}
        else if(status===0x80||status===0x90){this.r[16]=byte;this.r[20]|=64;}
        else if(status===0xb8||status===0xc8)this.r[20]|=0x84;
        else if(status===0xc0){this.r[20]|=0x400;this.targetConfig(time,true);}
        else if(status===0xa0){this.r[20]|=16;this.r[24]=0;this.target.pending=false;}
        else if(status===0){this.r[20]|=0x100;this.targetConfig(time,true);}
        this.flags();
      }
      update(time){if(!this.on()){this.controller.reset();this.target.reset();this.master=false;env.drive(this.name,'scl',0,time);env.drive(this.name,'sda',0,time);this.next=Infinity;return;}
        if(this.r[0]&0x8000){this.reset();return;}
        if(this.r[0]&0x2)throw new Error(this.name+' SMBus timing/PEC is not implemented');
        this.targetConfig(time);this.flags();this.schedule();
      }
      schedule(){this.next=this.controller.next;}
      start(time){if(this.controller.busy)return;const repeated=this.master;this.master=true;this.address=true;this.r[24]|=3;
        this.controller.start(repeated,this.half(),time,()=>{this.r[0]&=~0x100;this.r[20]|=1;this.flags();});this.schedule();}
      stop(time){if(this.controller.busy)return;this.controller.stop(this.half(),time,()=>{this.r[0]&=~0x200;this.r[24]=0;this.master=false;this.flags();});this.schedule();}
      receive(time){if(!this.master||!this.reading||this.controller.busy||(this.r[20]&64))return;
        const ack=!!(this.r[0]&0x400);this.controller.transfer(255,true,ack,this.half(),time,(event,value)=>{
          if(event==='arbitration'){this.lost();return;}
          if(this.r[20]&64)this.r[20]|=0x800;else{this.r[16]=value;this.r[20]|=64;}this.r[20]|=4;this.flags();
          if((this.r[0]&0x200)&&!ack)this.stop(env.now());});this.schedule();}
      lost(){this.r[20]|=0x200;this.r[24]&=~1;this.master=false;this.flags();}
      sample(time){if(!this.on())return;this.controller.sample(time);if(!this.master){this.targetConfig(time);this.target.sample(time);}this.schedule();}
      advance(time){if(!this.on())return;this.controller.advance(time);this.schedule();}
      read(off,time){if(off===20){this.srRead=true;return this.r[20];}
        if(off===24){const value=this.r[24];if(this.srRead&&(this.r[20]&2)){this.r[20]&=~2;
            if(this.master){if(this.reading)this.receive(time);else this.r[20]|=128;}
            else{if(this.reading){this.r[20]|=128;this.flags();}else this.targetConfig(time,true);}}
          this.srRead=false;return value;}
        if(off===16){const v=this.r[16];this.r[20]&=~0x44;if(this.master){if(!(this.r[0]&0x200))this.receive(time);}else this.targetConfig(time,true);return v;}
        return this.r[off]??0;}
      write(off,value,mask,time){
        if(off===20){this.r[20]&=(value|~mask)|0xff;return;}
        if(off===16){this.r[16]=value&mask&255;if(!this.on())return;
          if(!this.master){this.r[20]&=~0x84;this.targetConfig(time,true);return;}
          if(this.controller.busy)return;
          const address=this.address,tenHeader=address===true&&(value&0xf9)===0xf0,tenLow=address==='ten-low';
          if(address){if(!tenLow)this.reading=!!(value&1);this.r[20]&=~9;this.address=tenHeader?'ten-low':false;}
          this.r[20]&=~0x84;
          this.controller.transfer(value&255,false,false,this.half(),time,(event,ack)=>{
            if(event==='arbitration'){this.lost();return;}if(!ack)this.r[20]|=0x400;
            else if(tenHeader)this.r[20]|=8;
            else if(address){this.r[20]|=2;this.r[24]=3|(this.reading?0:4);}
            else this.r[20]|=0x84;this.flags();});this.schedule();return;
        }
        this.r[off]=merge(this.r[off]??0,value,mask);
        if(off===0&&this.srRead&&(this.r[20]&16)){this.r[20]&=~16;this.srRead=false;}
        this.update(time);if(!this.on())return;
        if(off===0){if(this.r[0]&0x100)this.start(time);else if(this.r[0]&0x200){if(!this.controller.busy&&!(this.r[20]&64))this.stop(time);}}
      }
    }
    for(const [name,base,bus,gate,irq] of [
      ['USART1',f4?0x40011000:0x40013800,'apb2',f4?4:14,53],['USART2',0x40004400,'apb1',17,54],['USART3',0x40004800,'apb1',18,55],
      ...(f4?[['UART4',0x40004c00,'apb1',19,68],['UART5',0x40005000,'apb1',20,69],['USART6',0x40011400,'apb2',5,87],['UART7',0x40007800,'apb1',30,98],['UART8',0x40007c00,'apb1',31,99]]:[])])units.push(new USART(name,base,bus,gate,irq));
    for(const [name,base,bus,gate,irq] of [
      ['SPI1',0x40013000,'apb2',12,51],['SPI2',0x40003800,'apb1',14,52],
      ...(f4?[['SPI3',0x40003c00,'apb1',15,67],['SPI4',0x40013400,'apb2',13,100],['SPI5',0x40015000,'apb2',20,101],['SPI6',0x40015400,'apb2',21,102]]:[])])units.push(new SPI(name,base,bus,gate,irq));
    for(const [name,base,gate,irq,errorIrq] of [['I2C1',0x40005400,21,47,48],['I2C2',0x40005800,22,49,50],...(f4?[['I2C3',0x40005c00,23,88,89]]:[])])units.push(new I2C(name,base,'apb1',gate,irq,errorIrq));
    const pages=new Map(units.map(u=>[u.base>>>8,u]));
    const deadlines=global.CircuitAliveSTM32.deadlines(units);
    const locate=address=>{const u=pages.get(address>>>8);return u&&address<u.base+(u instanceof I2C?0x28:u instanceof SPI?0x24:0x1c)?u:null;};
    return {units,repeatableRead(address){const u=locate(address);
        // Call only after the real read: SPI's DR/SR overrun clearing and
        // SR/CR mode-fault sequence have already performed their side effects.
        if(u instanceof USART&&address===u.base)return env.enabled(u.bus,u.gate)?u.r[0]:0;
        if(u instanceof SPI&&address===u.base+8)return env.enabled(u.bus,u.gate)?u.r[8]:0;
        return null;},
      read(address){const u=locate(address);return u?{value:env.enabled(u.bus,u.gate)?u.read(address-u.base,env.now()):0}:null;},
      write(address,value,mask){const u=locate(address);if(!u)return false;if(env.enabled(u.bus,u.gate))u.write(address-u.base,value,mask,env.now());return true;},
      sample:(time,changed)=>units.forEach(u=>{
        if(changed&&env.changed&&u instanceof USART
            &&!env.changed(u.name,'rx',changed)&&!env.changed(u.name,'cts',changed))return;
        u.sample(time);
      }),advance:deadlines.advance,
      next:deadlines.next,refresh:()=>units.forEach(u=>u.update(env.now())),
      reset(bus,mask){units.forEach(u=>{if(u.bus===bus&&(mask&(1<<u.gate))){u.reset();u.update(env.now());}});}};
  };
})(globalThis);
