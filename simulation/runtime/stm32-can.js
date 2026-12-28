/* bxCAN register controller and classic CAN 2.0 electrical bit engine.
 * RM0008/RM0090: three TX mailboxes, two RX FIFOs, shared acceptance filters.
 * SPDX-License-Identifier: GPL-3.0-or-later */
(function(global){
  'use strict';
  const merge=(a,b,m)=>((a&~m)|(b&m))>>>0;
  const bits=(value,count)=>Array.from({length:count},(_,i)=>(value>>>(count-i-1))&1);
  function crc(data){let value=0;for(const bit of data){const top=((value>>>14)^bit)&1;value=(value<<1)&32767;if(top)value^=0x4599;}return value;}
  function frame(mailbox){
    const id=mailbox[0],extended=!!(id&4),remote=!!(id&2),length=Math.min(8,mailbox[1]&15);
    const data=[0,...bits(id>>>21,11),extended?1:+remote,+extended];
    if(extended)data.push(...bits((id>>>3)&0x3ffff,18),+remote,0);
    data.push(0,...bits(length,4));
    if(!remote)for(let i=0;i<length;i++)data.push(...bits((mailbox[2+(i>>>2)]>>>((i&3)*8))&255,8));
    const arbitration=extended?32:13,wire=[],source=data.concat(bits(crc(data),15));let last=-1,run=0,arbitrationEnd=0;
    for(let i=0;i<source.length;i++){
      const b=source[i];wire.push(b);if(i===arbitration)arbitrationEnd=wire.length-1;
      run=b===last?run+1:1;last=b;if(run===5){wire.push(b^1);last=b^1;run=1;}
    }
    const ack=wire.length+1;wire.push(1,1,1,...Array(10).fill(1));
    return {wire,ack,arbitrationEnd,id:id&~1,length,data:mailbox.slice(2)};
  }
  global.createSTM32CAN=function(env){
    const count=env.f4?2:1,filterCount=env.f4?28:14;
    let filter={control:env.f4?0x2a1c0e01:1,mode:0,scale:0,fifo:0,active:0,
      banks:Array.from({length:filterCount},()=>[0,0])};
    const units=[];
    class CAN {
      constructor(index){this.index=index;this.name='CAN'+(index+1);this.base=0x40006400+index*0x400;this.gate=25+index;this.reset();}
      reset(){this.r={0:0x10002,4:0xc02,8:0x1c000000,12:0,16:0,20:0,24:0,28:0x01230000};
        this.tx=Array.from({length:3},()=>[0,0,0,0]);this.fifo=[[],[]];this.current=null;this.rx=null;this.last=true;this.ackUntil=Infinity;this.ackAt=Infinity;this.retry=Infinity;this.next=Infinity;this.errors=[0,0];}
      on(){return env.enabled('apb1',25)&&(!this.index||env.enabled('apb1',26))&&!(this.r[0]&3)&&!(this.r[24]&4);}
      period(){const timing=this.r[28];return ((timing&1023)+1)*(3+((timing>>>16)&15)+((timing>>>20)&7))/env.frequency('apb1');}
      line(value,time){env.drive(this.name,'tx',value?2:1,time);}
      flags(){const ie=this.r[20],irq=this.index?79:35;
        if((this.r[8]&0x10101)&&(ie&1))env.irq(irq);
        for(let n=0;n<2;n++)if(((this.fifo[n].length&&(ie&(2<<(n*3))))||((this.r[12+n*4]&8)&&(ie&(4<<(n*3))))||((this.r[12+n*4]&16)&&(ie&(8<<(n*3))))))env.irq(irq+1+n);
        if((this.r[24]&7)&&(ie&0x8700)||(this.r[4]&0x1c)&&(ie&0x18000))env.irq(this.index?82:38);
      }
      error(code,tx=false){this.errors[+tx]=Math.min(255,this.errors[+tx]+(tx?8:1));
        const rec=this.errors[0],tec=this.errors[1];this.r[24]=(code<<4)|(tec<<16)|(rec<<24)|(rec>=96||tec>=96?1:0)|(rec>=128||tec>=128?2:0)|(tec>=255?4:0);
        this.r[4]|=4;this.flags();}
      accept(id){if(filter.control&1)return null;
        const split=env.f4?Math.min(28,(filter.control>>>8)&63):14;
        for(let n=this.index?split:0;n<(this.index?filterCount:split);n++){
          if(!(filter.active&(1<<n)))continue;const bank=filter.banks[n];let match=false;
          if(filter.scale&(1<<n))match=filter.mode&(1<<n)?bank.some(v=>(v>>>0)===(id>>>0)):((id&bank[1])>>>0)===((bank[0]&bank[1])>>>0);
          else{const value=((id>>>16)&0xffe0)|((id&2)<<3)|((id&4)<<1)|((id>>>18)&7);
            const half=[bank[0]&65535,bank[0]>>>16,bank[1]&65535,bank[1]>>>16];
            match=filter.mode&(1<<n)?half.includes(value):(value&half[1])===(half[0]&half[1])||(value&half[3])===(half[2]&half[3]);}
          if(match)return {fifo:+!!(filter.fifo&(1<<n)),index:n};
        }return null;
      }
      receive(id,length,data,time){const hit=this.accept(id);if(!hit)return;
        const fifo=this.fifo[hit.fifo],off=12+hit.fifo*4;
        const value=[id>>>0,(length&15)|(hit.index<<8)|((Math.floor(time/this.period())&65535)<<16),...data];
        if(fifo.length===3){this.r[off]|=16;if(!(this.r[0]&8))fifo[2]=value;}else fifo.push(value);
        if(fifo.length===3)this.r[off]|=8;this.flags();
      }
      begin(time){if(!this.on()||this.current||Number.isFinite(this.retry)&&time<this.retry||this.r[28]&0x80000000&&!(this.r[28]&0x40000000))return;
        const pending=this.tx.map((m,i)=>m[0]&1?i:-1).filter(i=>i>=0);if(!pending.length)return;
        pending.sort((a,b)=>(this.r[0]&4)?a-b:(this.tx[a][0]>>>0)-(this.tx[b][0]>>>0));const mailbox=pending[0],packet=frame(this.tx[mailbox]);
        this.current={...packet,mailbox,index:0,sample:time+this.period()*.75,edge:time+this.period(),acknowledged:false};
        if(this.r[28]&0x40000000){this.current.sample=Infinity;this.current.edge=time+packet.wire.length*this.period();}
        else this.line(0,time);this.schedule();
      }
      finish(success,time,arbitration=false){const c=this.current;if(!c)return;const shift=c.mailbox*8;
        if(success||this.r[0]&16){this.tx[c.mailbox][0]&=~1;this.r[8]|=(1<<(26+c.mailbox))|((success?3:arbitration?5:9)<<shift);}
        if(success){if(this.errors[1])this.errors[1]--;if(this.r[28]&0x40000000)this.receive(c.id,c.length,c.data,time);}
        else if(!arbitration)this.error(3,true);
        if(arbitration&&this.rx)this.rx.own=false;
        this.current=null;this.line(1,time);this.retry=this.tx.some(m=>m[0]&1)?time+this.period()*11:Infinity;this.flags();this.schedule();
      }
      decode(time){const r=this.rx,b=r.bits;
        if(b.length===14)r.extended=!!b[13];
        const header=r.extended?39:19;if(b.length<header)return;
        const number=(start,n)=>b.slice(start,start+n).reduce((v,bit)=>v*2+bit,0);
        const remote=!!b[r.extended?32:12],length=Math.min(8,number(header-4,4)),total=header+(remote?0:length*8)+15;
        if(b.length<total)return;
        const correct=crc(b.slice(0,total-15))===number(total-15,15);
        if(!correct){this.error(6);this.rx=null;return;}
        let id=(number(1,11)<<21)|(remote?2:0);if(r.extended)id|=(number(14,18)<<3)|4;
        const data=[0,0];for(let i=0;i<(remote?0:length);i++)data[i>>>2]|=number(header+i*8,8)<<((i&3)*8);
        r.result={id:id>>>0,length,data};r.complete=true;
        if(!r.own&&!(this.r[28]&0x80000000)){this.ackAt=r.next-this.period()*.75+this.period()*(r.stuff?3:2);this.ackUntil=this.ackAt+this.period();}
        r.delivery=r.next+this.period()*10;
      }
      sample(time){const bit=!!env.read(this.name,'rx');
        if(!bit&&env.enabled('apb1',this.gate)&&(this.r[0]&32)&&(this.r[4]&2)){this.r[0]&=~2;this.r[4]&=~2;this.r[4]|=8;this.flags();}
        if(!this.on()){this.last=bit;return;}
        if(!this.rx&&this.last&&!bit&&!(this.r[28]&0x40000000))this.rx={bits:[],next:time+this.period()*.75,last:-1,run:0,stuff:false,complete:false,own:!!this.current};
        this.last=bit;this.schedule();
      }
      advance(time){if(!this.on())return;let budget=0;
        while(this.next<=time+1e-15){if(++budget>100000)throw new Error('CAN event budget exceeded');const when=this.next,c=this.current,r=this.rx,p=this.period();
          if(this.ackAt<=when+1e-15){this.line(0,this.ackAt);this.ackAt=Infinity;}
          if(this.ackUntil<=when+1e-15){this.line(1,this.ackUntil);this.ackUntil=Infinity;}
          if(r&&r.next<=when+1e-15){
            if(r.complete){if(r.delivery<=when+1e-15){if(!r.own)this.receive(r.result.id,r.result.length,r.result.data,when);this.rx=null;}else r.next=r.delivery;}
            else{const bit=+!!env.read(this.name,'rx');
              if(r.stuff){if(bit===r.last){this.error(1);this.rx=null;}else{r.last=bit;r.run=1;r.stuff=false;}}
              else{r.bits.push(bit);r.run=bit===r.last?r.run+1:1;r.last=bit;r.stuff=r.run===5;this.decode(when);}
              if(this.rx)r.next=when+p;
            }
          }
          if(c&&c.sample<=when+1e-15){const wire=!!env.read(this.name,'rx');
            if(c.index===c.ack)c.acknowledged=!wire;
            else if(c.index<=c.arbitrationEnd&&c.wire[c.index]&&!wire){this.finish(false,when,true);}
            else if(c.index!==c.ack&&!c.wire[c.index]&&wire){this.error(5,true);this.finish(false,when);}
            if(this.current)c.sample=Infinity;
          }
          if(this.current&&c.edge<=when+1e-15){
            if(this.r[28]&0x40000000)this.finish(true,when);
            else if(++c.index>=c.wire.length)this.finish(c.acknowledged,when);
            else{this.line(c.wire[c.index],when);c.edge=when+p;c.sample=when+p*.75;}
          }
          if(!this.current&&this.retry<=when+1e-15){this.retry=Infinity;this.begin(when);}
          this.schedule();
        }
      }
      schedule(){this.next=Math.min(this.current?.edge??Infinity,this.current?.sample??Infinity,this.rx?.next??Infinity,this.ackAt,this.ackUntil,this.retry);}
      refresh(time){if(!this.on()){if(!this.current)this.line(1,time);}else this.begin(time);this.flags();this.schedule();}
      read(o){if(o===12||o===16)return (this.r[o]&~3)|this.fifo[(o-12)/4].length;
        if(o>=0x180&&o<0x1b0)return this.tx[(o-0x180)>>>4][(o>>>2)&3];
        if(o>=0x1b0&&o<0x1d0)return this.fifo[(o-0x1b0)>>>4][0]?.[(o>>>2)&3]??0;return this.r[o]??0;}
      write(o,v,m,time){const value=v&m;
        if(o===0){if(value&0x8000){this.reset();return;}this.r[0]=merge(this.r[0],v,m);this.r[4]=(this.r[4]&~3)|((this.r[0]&1)?1:(this.r[0]&2)?2:0);}
        else if(o===4)this.r[4]&=~(value&0x1c);
        else if(o===8){for(let n=0;n<3;n++){if(value&(1<<(n*8)))this.r[8]&=~(15<<(n*8));if(value&(128<<(n*8))){if(this.current?.mailbox===n)this.finish(false,time);this.tx[n][0]&=~1;this.r[8]|=(1<<(26+n))|(1<<(n*8));}}}
        else if(o===12||o===16){const fifo=this.fifo[(o-12)/4];if(value&32)fifo.shift();this.r[o]&=~(value&24);}
        else if(o>=0x180&&o<0x1b0){const n=(o-0x180)>>>4,i=(o>>>2)&3;if(!(this.tx[n][0]&1)){this.tx[n][i]=merge(this.tx[n][i],v,m);if(i===0&&value&1)this.r[8]&=~(1<<(26+n));}}
        else if(o===20||o===28)this.r[o]=merge(this.r[o]??0,v,m);
        else if(o===24)this.r[24]=merge(this.r[24],v,m&0x70);
        this.refresh(time);
      }
    }
    for(let n=0;n<count;n++)units.push(new CAN(n));
    return {units,read(address){const o=address-0x40006400;
        if(o>=0x200&&o<0x320){if(!env.enabled('apb1',25))return {value:0};
          if(o>=0x240){const n=(o-0x240)>>>3;return {value:filter.banks[n]?.[(o>>>2)&1]??0};}
          return {value:({512:filter.control,516:filter.mode,524:filter.scale,532:filter.fifo,540:filter.active})[o]??0};}
        const u=units.find(u=>address>=u.base&&address<u.base+0x200);return u?{value:env.enabled('apb1',u.gate)?u.read(address-u.base):0}:null;},
      write(address,value,mask){const o=address-0x40006400;
        if(o>=0x200&&o<0x320){if(!env.enabled('apb1',25))return true;
          if(o===0x200)filter.control=merge(filter.control,value,mask);
          else if(filter.control&1){if(o>=0x240){const n=(o-0x240)>>>3;if(filter.banks[n])filter.banks[n][(o>>>2)&1]=merge(filter.banks[n][(o>>>2)&1],value,mask);}
            else{const key=({516:'mode',524:'scale',532:'fifo',540:'active'})[o];if(key)filter[key]=merge(filter[key],value,mask);}}return true;}
        const u=units.find(u=>address>=u.base&&address<u.base+0x200);if(!u)return false;if(env.enabled('apb1',u.gate))u.write(address-u.base,value,mask,env.now());return true;},
      sample:time=>units.forEach(u=>u.sample(time)),advance:time=>units.forEach(u=>u.advance(time)),
      next:()=>Math.min(...units.map(u=>u.next)),flags:()=>units.forEach(u=>u.flags()),refresh:()=>units.forEach(u=>u.refresh(env.now())),
      reset(bus,mask){if(bus==='apb1')units.forEach(u=>{if(mask&(1<<u.gate))u.reset();});},
      presentation:()=>units.map(u=>({name:u.name,queued:u.tx.filter(t=>t[0]&1).length,received:u.fifo.map(f=>f.length),errors:u.errors.slice()}))};
  };
})(globalThis);
