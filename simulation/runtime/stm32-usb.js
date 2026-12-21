/* STM32 USB FS device controllers and firmware-owned endpoint transactions.
 * RM0008 USB/PMA and RM0090 OTG_FS device register maps; no RF/bit waveform.
 * SPDX-License-Identifier: GPL-3.0-or-later */
(function(global){
  'use strict';
  const COMPLETE=1,STALL=2,CANCELLED=3,DISCONNECTED=5;
  global.createSTM32USB=function(env){
    const f4=env.f4,base=f4?0x50000000:0x40005c00;
    let reg,ep,pma,rxStatus,rxWords,queues,done,resetPending=false,resetAt=Infinity,connected=true,frame=0,lastFrame=0,nextPump=Infinity;
    const merge=(a,b,m)=>((a&~m)|(b&m))>>>0;
    function initialize(){
      reg=Object.create(null);ep=Array.from({length:8},()=>({value:0,intr:0,out:0,tx:[],ctl:0,outctl:0,size:0,outsize:0}));
      pma=new Uint8Array(512);rxStatus=[];rxWords=[];queues=Array.from({length:16},()=>[]);done=[];frame=lastFrame=0;nextPump=Infinity;
      reg[0x40]=3;reg[0x804]=2;
    }
    initialize();
    const clock=()=>env.enabled(f4?'ahb2':'apb1',f4?7:23);
    const ready=()=>clock()&&connected&&(f4?!(reg[0x804]&2)&&!!(reg[0x38]&0x10000):!(reg[0x40]&3)&&!!(reg[0x4c]&128));
    function finish(q,result=COMPLETE){
      done.push({...q.request,result,data:q.inputData,requestedLength:q.offset,at:env.now()});
      queues[q.queue].shift();
    }
    function abort(result){
      const at=env.now();done=done.map(r=>r.at>at?{...r,result,data:[],requestedLength:0,at}:r);
      for(const list of queues)for(const q of list)done.push({...q.request,result,data:[],requestedLength:0,at});queues.forEach(q=>q.length=0);
    }
    function busReset(){
      for(const e of ep){e.value=0;e.ctl=e.outctl=e.intr=e.out=e.size=e.outsize=0;e.tx=[];}
      rxStatus=[];rxWords=[];
      if(f4){reg[0x800]=(reg[0x800]??0)&~0x7f0;reg[0x14]=(reg[0x14]??0)|0x3000;reg[0x808]=0;}
      else{reg[0x4c]=128;reg[0x44]=(reg[0x44]??0)|0x400;}
    }
    function interrupt(){
      if(!clock())return;
      if(f4){
        let mask=0;
        for(let n=0;n<4;n++){
          const e=ep[n];
          if(e.ctl&0x80000000&&e.size>e.tx.length*4&&(reg[0x834]&(1<<n)))e.intr|=128;else e.intr&=~128;
          if(e.intr&((reg[0x810]??0)|((reg[0x834]&(1<<n))?128:0)))mask|=1<<n;
          if(e.out&(reg[0x814]??0))mask|=1<<(16+n);
        }
        reg[0x818]=mask>>>0;
        let flags=(reg[0x14]??0)&~0xc0010;
        if(rxStatus.length)flags|=16;
        if(mask&(reg[0x81c]??0)&65535)flags|=0x40000;
        if(mask&(reg[0x81c]??0)&0xffff0000)flags|=0x80000;
        reg[0x14]=flags>>>0;
        if((reg[8]&1)&&flags&(reg[0x18]??0))env.irq(16+67);
      }else{
        let ctr=0;
        for(let n=7;n>=0;n--){const e=ep[n].value;if(e&0x8080)ctr=0x8000|n|((e&0x8000)?16:0);}
        reg[0x44]=((reg[0x44]??0)&~0x801f)|ctr;
        if(reg[0x44]&(reg[0x40]??0)&0xff00)env.irq(16+20);
      }
    }
    const word=offset=>(pma[offset]|pma[offset+1]<<8)>>>0;
    const putWord=(offset,value)=>{pma[offset]=value&255;pma[offset+1]=(value>>>8)&255;};
    function mps(n,input){if(!f4)return 64;const ctl=input?ep[n].ctl:ep[n].outctl;return n?Math.max(1,ctl&0x7ff):[64,32,16,8][ctl&3];}
    function receive(n,bytes,setup){
      const e=ep[n];
      if(f4){
        if(e.outctl&0x200000)return STALL;
        if((!(e.outctl&0x80000000)&&!(setup&&n===0&&(e.outsize&0x60000000)))||rxStatus.length>=32)return 0;
        rxStatus.push({status:n|(bytes.length<<4)|((setup?6:2)<<17),bytes});
        e.outctl=(e.outctl&~0x80000000)>>>0;e.outsize=Math.max(0,(e.outsize&0x7ffff)-bytes.length);e.out|=setup?8:1;
      }else{
        const status=(e.value>>>12)&3;if(status===1&&!setup)return STALL;if(status!==3||e.value&0x8000)return 0;
        const table=(reg[0x50]??0)+n*8,offset=word(table+4),count=word(table+6);
        const capacity=count&0x8000?(((count>>>10)&31)+1)*32:((count>>>10)&31)*2;
        if(offset+bytes.length>pma.length||bytes.length>capacity){reg[0x44]|=0x4000;return STALL;}
        pma.set(bytes,offset);putWord(table+6,(count&0xfc00)|bytes.length);
        e.value=((e.value&~0x3800)|0xa000|(setup?0x800:0))^0x4000;
      }
      return COMPLETE;
    }
    function transmit(n,maximum){
      const e=ep[n];let bytes;
      if(f4){
        if(e.ctl&0x200000)return STALL;
        if(!(e.ctl&0x80000000))return null;
        const count=Math.min(e.size&0x7ffff,mps(n,true));
        if(e.tx.length*4<count)return null;
        bytes=[];for(let i=0;i<count;i++)bytes.push((e.tx[i>>>2]>>>((i&3)*8))&255);
        e.tx.splice(0,Math.ceil(count/4));e.size=Math.max(0,(e.size&0x7ffff)-count);
        if(!(e.size&0x7ffff)){e.ctl=(e.ctl&~0x80000000)>>>0;e.intr|=1;}
      }else{
        const status=(e.value>>>4)&3;if(status===1)return STALL;if(status!==3||e.value&128)return null;
        const table=(reg[0x50]??0)+n*8,offset=word(table),count=word(table+2)&1023;
        if(offset+count>pma.length)return STALL;
        bytes=Array.from(pma.slice(offset,offset+count));e.value=((e.value&~0x30)|0xa0)^0x40;
      }
      if(bytes.length>maximum)return STALL;
      return bytes;
    }
    function pump(q){
      const r=q.request,n=r.endpoint,isControl=r.type===3||r.type===4;
      if(q.phase==='setup'){
        const result=receive(0,r.setup,true);if(!result)return;if(result===STALL){finish(q,STALL);return;}
        q.phase=q.length?'data':'status';return;
      }
      if(q.phase==='data'){
        if(r.input){
          const bytes=transmit(n,q.length-q.offset);if(bytes===null)return;if(bytes===STALL){finish(q,STALL);return;}
          q.inputData.push(...bytes);q.offset+=bytes.length;
          if(bytes.length<(r.packetSize??64)||q.offset>=q.length){if(isControl)q.phase='status';else finish(q);}
        }else{
          const bytes=r.data.slice(q.offset,q.offset+Math.min(mps(n,false),r.packetSize??64)),result=receive(n,bytes,false);if(!result)return;
          if(result===STALL){finish(q,STALL);return;}q.offset+=bytes.length;
          if(q.offset>=q.length){if(isControl)q.phase='status';else finish(q);}
        }
        return;
      }
      if(q.phase==='status'){
        const result=r.input?receive(0,[],false):transmit(0,0);if(result===null||result===0)return;
        if(result===STALL){finish(q,STALL);return;}finish(q);
      }
    }
    function advance(time){
      if(!clock())return;
      const tick=Math.floor(time*1000+1e-8);frame=tick&2047;
      if(ready()&&tick!==lastFrame){if(f4)reg[0x14]=(reg[0x14]??0)|8;else reg[0x44]=(reg[0x44]??0)|0x200;}lastFrame=tick;
      if(resetPending&&(f4?ready():connected&&!(reg[0x40]&3)&&!!(reg[0x40]&0x400))){if(resetAt===Infinity)resetAt=time+.010;if(time+1e-12>=resetAt){busReset();resetPending=false;resetAt=Infinity;}}
      if(ready()&&!resetPending)for(const list of queues)if(list.length)pump(list[0]);
      // Pending token/endpoint handshakes need their own deadline even when
      // SOF interrupts are masked and the firmware is asleep. MMIO can still
      // advance them sooner, as in the original functional transaction model.
      nextPump=ready()&&!resetPending&&queues.some(list=>list.length)?time+1e-6:Infinity;
      interrupt();
    }
    function exchange(requests,acceptedTime=env.now()){
      if(!Array.isArray(requests)||requests.length>128)throw new Error('Invalid USB transaction batch');
      for(const r of requests){
        if(!Number.isSafeInteger(r.id)||r.id<0||!Number.isInteger(r.type)||r.type<0||r.type>8)throw new Error('Invalid USB transaction identity');
        if(r.type===8){for(const list of queues){const i=list.findIndex(q=>q.request.id===r.id);if(i>=0)list.splice(i,1);}continue;}
        if(r.type===0){connected=true;continue;}
        if(r.type===1){connected=false;abort(DISCONNECTED);continue;}
        if(r.type===2){abort(DISCONNECTED);resetPending=true;resetAt=Infinity;continue;}
        if(!Number.isInteger(r.endpoint)||r.endpoint<0||r.endpoint>=8
          ||!Number.isInteger(r.requestedLength)||r.requestedLength<0||r.requestedLength>16384
          ||!Array.isArray(r.data)||r.data.length>16384||r.data.some(b=>!Number.isInteger(b)||b<0||b>255)
          ||!Array.isArray(r.setup)||r.setup.length!==8||r.setup.some(b=>!Number.isInteger(b)||b<0||b>255)
          ||typeof r.input!=='boolean')throw new Error('Invalid USB transaction payload');
        if(done.length+queues.reduce((n,q)=>n+q.length,0)>=128)throw new Error('USB pending transaction limit exceeded');
        if(queues.some(list=>list.some(q=>q.request.id===r.id)))throw new Error('Duplicate USB transaction identity');
        if(r.type===7||(f4&&r.endpoint>=4)){done.push({...r,result:STALL,data:[],requestedLength:0,at:env.now()});continue;}
        const control=r.type===3||r.type===4;
        if(control&&(r.endpoint!==0||r.requestedLength!==(r.setup[6]|r.setup[7]<<8)||r.input!==!!(r.setup[0]&128)))throw new Error('Inconsistent USB control transfer');
        if(!r.input&&r.data.length!==r.requestedLength)throw new Error('Incomplete USB OUT payload');
        const queue=r.endpoint+(r.input&&r.endpoint?8:0);
        queues[queue].push({request:r,queue,phase:control?'setup':'data',length:r.requestedLength,offset:0,inputData:[]});
        nextPump=Math.min(nextPump,env.now());
      }
      done.sort((a,b)=>a.at-b.at);const result=[];let bytes=0;
      while(done.length&&done[0].at<=acceptedTime+1e-15&&result.length<32&&bytes+done[0].data.length<=65536){const r=done.shift();bytes+=r.data.length;result.push(r);}
      return result;
    }
    function read(address){
      if(!f4&&address>=0x40006000&&address<0x40006400)return {value:word((address-0x40006000)>>>1)};
      const off=address-base;
      if(off<0||off>=(f4?0x11000:0x54))return null;
      if(!clock())return {value:0};interrupt();
      if(!f4){if(off<32)return {value:ep[off>>>2].value};if(off===0x48)return {value:frame};return {value:reg[off]??0};}
      if(off>=0x1000){const n=(off>>>12)-1;if(n<4)return {value:n===0?(rxWords.shift()??0):0};}
      if(off>=0x900&&off<0x980){const e=ep[(off-0x900)>>>5],o=off&31;return {value:o===0?e.ctl:o===8?e.intr:o===16?e.size:o===24?256:0};}
      if(off>=0xb00&&off<0xb80){const e=ep[(off-0xb00)>>>5],o=off&31;return {value:o===0?e.outctl:o===8?e.out:o===16?e.outsize:0};}
      if(off===0x10)return {value:0x80000000};if(off===0x40)return {value:0x20001200};if(off===0x808)return {value:(frame<<8)|6};
      if(off===0x1c||off===0x20){const packet=off===0x20?rxStatus.shift():rxStatus[0];
        if(packet&&off===0x20){rxWords=[];for(let i=0;i<packet.bytes.length;i+=4){let w=0;for(let j=0;j<4;j++)w|=(packet.bytes[i+j]??0)<<(8*j);rxWords.push(w>>>0);}}
        return {value:packet?.status??0};}
      return {value:reg[off]??0};
    }
    function write(address,value,mask){
      if(!f4&&address>=0x40006000&&address<0x40006400){const off=(address-0x40006000)>>>1;putWord(off,merge(word(off),value,mask));return true;}
      const off=address-base;if(off<0||off>=(f4?0x11000:0x54))return false;if(!clock())return true;
      if(!f4){
        if(off<32){const e=ep[off>>>2],v=value&mask,old=e.value;
          if((v&0x700)===0x100)throw new Error('STM32 USB double-buffered bulk endpoints are not implemented');
          e.value=(merge(old,v,mask&0x070f)&~0x7070)|((old^v)&0x7070);
          if((mask&0x8000)&&!(v&0x8000))e.value&=~0x8800;
          if((mask&128)&&!(v&128))e.value&=~128;
        }else if(off===0x44)reg[off]=(reg[off]??0)&(value|~mask);
        else if(off!==0x48){reg[off]=merge(reg[off]??0,value,mask);if(off===0x40&&(value&1)){for(const e of ep)e.value&=0x8080;reg[0x4c]=0;}}
      }else if(off>=0x1000){const n=(off>>>12)-1;if(n<4){if(ep[n].tx.length>=1024)throw new Error('USB transmit FIFO overflow');ep[n].tx.push(value>>>0);}}
      else if(off>=0x900&&off<0x980){const e=ep[(off-0x900)>>>5],o=off&31;
        if(o===0){e.ctl=merge(e.ctl,value,mask);if(value&0x40000000){e.ctl=(e.ctl&~0xc0000000)>>>0;e.intr|=2;}}
        if(o===8)e.intr&=~(value&mask);if(o===16){e.size=merge(e.size,value,mask);e.tx=[];}
      }else if(off>=0xb00&&off<0xb80){const e=ep[(off-0xb00)>>>5],o=off&31;
        if(o===0){e.outctl=merge(e.outctl,value,mask);if(value&0x40000000){e.outctl=(e.outctl&~0xc0000000)>>>0;e.out|=2;}}
        if(o===8)e.out&=~(value&mask);if(o===16)e.outsize=merge(e.outsize,value,mask);
      }else if(off===0x14)reg[off]=(reg[off]??0)&~(value&mask);
      else if(off===0x10){if(value&0x10){rxStatus=[];rxWords=[];}if(value&0x20)for(const e of ep)e.tx=[];}
      else reg[off]=merge(reg[off]??0,value,mask);
      interrupt();return true;
    }
    return {read,write,advance,interrupt,exchange,reset:()=>{abort(DISCONNECTED);const abandoned=done;initialize();done=abandoned;resetPending=true;resetAt=Infinity;},
      next:()=>Math.min(resetPending?resetAt:Infinity,ready()&&!resetPending?nextPump:Infinity,ready()&&((reg[f4?0x18:0x40]??0)&(f4?8:0x200))?(Math.floor(env.now()*1000+1e-8)+1)/1000:Infinity),
      presentation:()=>({controller:f4?'stm32-otg-fs':'stm32-usb-fs',connected:ready(),address:f4?((reg[0x800]??0)>>>4)&127:(reg[0x4c]??0)&127,
        pending:queues.reduce((n,q)=>n+q.length,0),isochronous:false})};
  };
})(globalThis);
