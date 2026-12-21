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
      reset(){this.r={0:0xc0,4:0,8:0,12:0,16:0,20:0,24:0};this.tx=null;this.holding=null;this.rx=null;this.next=Infinity;this.srRead=false;this.lastRX=true;this.lastCTS=false;this.receiver=false;this.idleAt=Infinity;}
      on(){return env.enabled(this.bus,this.gate)&&!!(this.r[12]&0x2000);}
      period(){const brr=this.r[8],over=!!(this.r[12]&0x8000),div=over?((brr&0xfff0)>>1)+(brr&7):brr;return div/env.frequency(this.bus);}
      format(){return {bits:this.r[12]&0x1000?9:8,parity:!!(this.r[12]&0x400),odd:!!(this.r[12]&0x200),stops:[1,.5,2,1.5][(this.r[16]>>12)&3]};}
      line(v,time){env.drive(this.name,'tx',v?2:1,time);}
      flags(){const sr=this.r[0],cr=this.r[12];
        if(this.on()&&((sr&0x80)&&(cr&0x80)||(sr&0x40)&&(cr&0x40)||(sr&0x20)&&(cr&0x20)||(sr&0x10)&&(cr&0x10)||(sr&1)&&(cr&0x100)||(sr&14)&&(this.r[20]&1)||(sr&512)&&(this.r[20]&1024)))env.irq(this.irq);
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
        this.holding=null;this.r[0]|=0x80;this.r[0]&=~0x40;
        this.tx={frame,index:0,next:time+p,period:p,stops:format.stops};this.line(0,time);this.flags();
      }
      update(time){if(!this.on()){this.tx=this.rx=null;this.receiver=false;this.idleAt=Infinity;env.drive(this.name,'tx',0,time);env.drive(this.name,'rts',0,time);this.next=Infinity;return;}
        if(!(this.r[20]&256))env.drive(this.name,'rts',0,time);
        const receiver=!!(this.r[12]&4),format=this.format();
        if(receiver&&!this.receiver&&this.period()>0)this.idleAt=time+this.period()*(1+format.bits+format.stops);
        if(!receiver){this.rx=null;this.idleAt=Infinity;}this.receiver=receiver;
        if(this.r[12]&8){if(!this.tx)this.line(1,time);this.start(time);}else env.drive(this.name,'tx',0,time);
        this.flags();this.schedule();
      }
      schedule(){this.next=Math.min(this.tx?this.tx.next:Infinity,this.rx?this.rx.next:Infinity,this.idleAt);}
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
        while(this.rx&&this.rx.next<=time+1e-15){
          const rx=this.rx,when=rx.next,bit=env.read(this.name,'rx');
          if(rx.index===-1){if(bit){this.rx=null;break;}rx.index=0;}
          else if(rx.index<rx.count){if(bit)rx.value|=1<<rx.index;rx.parity^=+bit;rx.index++;}
          else if(rx.format.parity&&rx.index===rx.count){if((rx.parity^(rx.format.odd?1:0))!==+bit)rx.errors|=1;rx.index++;}
          else{if(!bit)rx.errors|=2;if(this.r[0]&0x20)this.r[0]|=8;else{this.r[4]=rx.value;this.r[0]|=0x20|rx.errors;}
            this.rx=null;this.idleAt=when+rx.period*(rx.format.stops-.5+1+rx.format.bits+rx.format.stops);this.flags();break;}
          if(this.rx)rx.next=when+rx.period;
        }
        if(this.idleAt<=time+1e-15){this.idleAt=Infinity;if(!this.rx&&env.read(this.name,'rx')){this.r[0]|=16;this.flags();}}
        this.schedule();
      }
      sample(time){const bit=env.read(this.name,'rx');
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
        if(off===12||off===16||off===20){if((this.r[16]&0x4fff)||(this.r[20]&0x3c))throw new Error(this.name+' synchronous/LIN/IrDA/half-duplex/smartcard mode is not implemented');}
        this.update(time);
      }
    }
    class SPI {
      constructor(name,base,bus,gate,irq){Object.assign(this,{name,base,bus,gate,irq});this.reset();}
      reset(){this.r={0:0,4:0,8:2,12:0,16:7,20:0,24:0,28:0,32:2};this.engine=null;this.next=Infinity;this.overrunRead=false;this.rxRead=false;}
      on(){return env.enabled(this.bus,this.gate)&&!!(this.r[0]&64);}
      flags(){if(!this.on())return;const sr=this.r[8],cr=this.r[4];
        if((sr&1)&&(cr&64)||(sr&2)&&(cr&128)||(sr&0x70)&&(cr&32))env.irq(this.irq);
        if((sr&1)&&(cr&1))env.dma(this.name,'rx');if((sr&2)&&(cr&2))env.dma(this.name,'tx');}
      update(time){
        if(this.r[28]&0x800)throw new Error(this.name+' I2S mode is not implemented');
        env.drive(this.name,'nss',env.enabled(this.bus,this.gate)&&(this.r[0]&4)&&(this.r[4]&4)?(this.r[0]&64?1:2):0,time);
        if(!this.on()){this.engine=null;this.next=Infinity;for(const role of ['sck','mosi','miso'])env.drive(this.name,role,0,time);return;}
        if((this.r[0]&0xe400)||(this.r[4]&16))throw new Error(this.name+' CRC/bidirectional/receive-only/TI mode is not implemented');
        const cr=this.r[0],cfg={master:!!(cr&4),cpol:!!(cr&2),cpha:!!(cr&1),lsbFirst:!!(cr&128),bits:cr&0x800?16:8,
          halfPeriod:(2<<((cr>>3)&7))/env.frequency(this.bus)/2};
        if(!this.engine){this.engine=new global.CircuitAliveSerial.SPI({read:role=>role==='nss'&&(this.r[0]&0x200)?!!(this.r[0]&0x100):env.read(this.name,role),drive:(role,drive,when)=>env.drive(this.name,role,drive,when),complete:(value,when)=>{
            if(this.r[8]&1)this.r[8]|=64;else{this.r[12]=value;this.r[8]|=1;}
            this.r[8]&=~128;this.r[8]|=2;this.flags();}}, {sck:'sck',mosi:'mosi',miso:'miso',ss:'nss'});
          this.engine.configure(cfg,time);
        }else this.engine.config=cfg;
        this.flags();this.next=this.engine.next;
      }
      sample(time){if(!this.on()||!this.engine)return;
        if((this.r[0]&4)&&!(this.r[0]&0x200)&&!(this.r[4]&4)&&!env.read(this.name,'nss')){this.r[8]|=32;this.r[0]&=~64;this.update(time);return;}
        this.engine.sample(time);this.flags();this.next=this.engine.next;}
      advance(time){if(this.engine){this.engine.advance(time);this.next=this.engine.next;}}
      read(off){if(off===12){this.rxRead=true;this.r[8]&=~1;return this.r[12];}
        if(off===8){const value=this.r[8];if(this.rxRead)this.r[8]&=~64;this.rxRead=false;this.overrunRead=true;return value;}return this.r[off]??0;}
      write(off,value,mask,time){
        if(off===12){if(!this.on())return;if(this.engine.busy)return;this.r[8]=(this.r[8]&~2)|128;
          this.engine.start(value&mask,time);this.next=this.engine.next;return;}
        if(off===8){if(!(value&16))this.r[8]&=~16;return;}
        if(off===0&&this.overrunRead){this.r[8]&=~32;this.overrunRead=false;}
        this.r[off]=merge(this.r[off]??0,value,mask);this.update(time);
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
      targetConfig(time,clear=false){this.target.resume({address:(this.r[8]>>1)&127,mask:0,byte:this.r[16],ack:!!(this.r[0]&0x400),generalCall:!!(this.r[0]&0x40)},time,clear);}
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
        if((this.r[0]&0x2)||(this.r[8]&0x8000))throw new Error(this.name+' SMBus/10-bit addressing is not implemented');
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
          const address=this.address;if(address){this.reading=!!(value&1);this.r[20]&=~1;this.address=false;}
          this.r[20]&=~0x84;
          this.controller.transfer(value&255,false,false,this.half(),time,(event,ack)=>{
            if(event==='arbitration'){this.lost();return;}if(!ack)this.r[20]|=0x400;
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
