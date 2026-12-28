/* F427 SDIO host and FMC memory banks. Explicit virtual media are simulation
 * attachments, never host files; an absent SD card times out.
 * Register layout: ST RM0090 / stm32f427xx.h. SPDX-License-Identifier: GPL-3.0-or-later */
(function(global){
  'use strict';
  const merge=(a,b,m)=>((a&~m)|(b&m))>>>0;
  global.createSTM32Storage=function(env){
    if(!env.f4)return {read:()=>null,write:()=>false,memory:()=>null,advance(){},next:()=>Infinity,reset(){},flags(){}};
    const options=env.options||{},sdOptions=options.sdioCard,memories=[];
    const cards=new Map();let sdio,command=null,transfer=null,fifo=[],fmc,sdState=0,app=false,rca=0x1234,blockSize=512,eraseStart=0,eraseEnd=0;
    if(sdOptions){if(!Number.isInteger(sdOptions.blocks)||sdOptions.blocks<1024||sdOptions.blocks>0x40000000)throw new Error('Invalid virtual SD capacity');
      for(const entry of sdOptions.initial||[]){if(!Number.isInteger(entry.block)||entry.block<0||entry.block>=sdOptions.blocks||!Array.isArray(entry.data)||entry.data.length!==512||entry.data.some(v=>!Number.isInteger(v)||v<0||v>255))throw new Error('Invalid initial SD block');cards.set(entry.block,new Uint8Array(entry.data));}}
    for(const item of options.externalMemory||[]){
      if(!['sram','sdram'].includes(item.type)||!Number.isInteger(item.bank)||item.bank<1||item.bank>(item.type==='sdram'?2:4)||!Number.isInteger(item.bytes)||item.bytes<2||item.bytes>64*1024*1024)
        throw new Error('Invalid FMC memory attachment');
      if(memories.some(m=>m.type===item.type&&m.bank===item.bank))throw new Error('Duplicate FMC memory bank');
      memories.push({...item,base:(item.type==='sdram'?0xc0000000:0x60000000)+(item.bank-1)*(item.type==='sdram'?0x10000000:0x4000000),pages:new Map(),initialized:item.type!=='sdram',mode:0});
    }
    function reset(){sdio={0:0,4:0,8:0,12:0,16:0,20:0,24:0,28:0,32:0,36:0,40:0,44:0,48:0,52:0,56:0,60:0};command=transfer=null;fifo=[];
      fmc={};for(let n=0;n<4;n++){fmc[n*8]=0x30db;fmc[n*8+4]=0x0fffffff;fmc[0x104+n*8]=0x0fffffff;}fmc[0x140]=fmc[0x144]=0x2d0;fmc[0x148]=fmc[0x14c]=0x0fffffff;fmc[0x158]=0;
      for(const m of memories){m.initialized=m.type!=='sdram';m.mode=0;}
    }
    reset();
    const clock=()=>env.enabled('apb2',11)&&((sdio[0]&3)===3)&&!!(sdio[4]&256);
    const frequency=()=>((sdio[4]&0x400)?48000000:48000000/((sdio[4]&255)+2));
    const ready=()=>!!sdOptions&&clock();
    function status(){let v=sdio[52]&0x7ff;
      if(command)v|=0x800;if(transfer)v|=transfer.input?0x2000:0x1000;
      if(fifo.length<=16)v|=0x4000;if(fifo.length>=16)v|=0x8000;if(fifo.length===32)v|=0x30000;
      if(!fifo.length)v|=0xc0000;else v|=0x300000;return v>>>0;
    }
    function flags(){if(status()&sdio[60])env.irq(65);
      if(sdio[44]&8){if((sdio[44]&2)&&fifo.length)env.dma('SDIO','rx');else if(transfer&&!transfer.input&&fifo.length<32)env.dma('SDIO','tx');}}
    const cardStatus=()=>((sdState<<9)|0x100|(app?32:0))>>>0;
    function response(index,arg){const application=app;app=false;let value=cardStatus(),data=null,input=true,multi=false;
      if(application){if(index===41){sdState=1;value=0xc0ff8000;}
        else if(index===6){value=cardStatus();}
        else if(index===51){data=[2,5,0,0,0,0,0,0];}
        else if(index===13)data=Array(64).fill(0);else value|=0x400000;
      }else switch(index){
        case 0:sdState=0;rca=0x1234;break;
        case 2:case 10:sdState=index===2?2:sdState;return {long:[0x1b434153,0x494d3031,0x10123456,0x78010001]};
        case 3:sdState=3;value=rca<<16;break;
        case 6:data=Array(64).fill(0);data[13]=2;data[16]=arg&1;break;
        case 7:sdState=(arg>>>16)===rca?4:3;value=cardStatus();break;
        case 8:value=arg&0xfff;break;
        case 9:{const size=Math.max(0,Math.floor(sdOptions.blocks/1024)-1);return {long:[0x400e0032,0x5b590000|((size>>>16)&63),((size&65535)<<16)|0x7f80,0x0a400001]};}
        case 12:if(transfer){transfer=null;sdio[48]=0;}sdState=4;break;
        case 13:break;
        case 16:if(arg!==512)value|=0x20000000;else blockSize=arg;break;
        case 17:case 18:case 24:case 25:
          if(sdState!==4){value|=0x400000;break;}if(arg>=sdOptions.blocks){value|=0x80000000;break;}
          if(index>=24&&sdOptions.readOnly){value|=0x4000000;break;}
          input=index<24;multi=index===18||index===25;data={block:arg,multi};sdState=input?5:6;break;
        case 32:eraseStart=arg;break;case 33:eraseEnd=arg;break;
        case 38:if(!sdOptions.readOnly&&eraseStart<=eraseEnd&&eraseEnd<sdOptions.blocks){for(const key of cards.keys())if(key>=eraseStart&&key<=eraseEnd)cards.delete(key);}else value|=0x4000000;break;
        case 55:app=true;value|=32;break;
        default:value|=0x400000;
      }
      return {value:value>>>0,data,input,multi};
    }
    function startData(payload,input,time){const length=sdio[40]&0x1ffffff;
      if(!length||!(sdio[44]&1)){sdio.pending={payload,input};return;}
      if(!!(sdio[44]&2)!==input){sdio[52]|=8;return;}
      transfer={payload,input,offset:0,length,next:time+wordTime(),deadline:time+Math.max(1,sdio[36])/frequency(),buffer:new Uint8Array(512)};
      sdio[48]=length;
    }
    function wordTime(){return 32/([1,4,8][(sdio[4]>>>11)&3]||1)/frequency();}
    function byteAt(t,i){if(Array.isArray(t.payload))return t.payload[i]??0;
      const block=t.payload.block+Math.floor(i/512);return cards.get(block)?.[i%512]??255;}
    function completeData(){sdio[52]|=0x100|0x400;sdio[44]&=~1;sdio[48]=0;transfer=null;sdState=4;flags();}
    function advance(time){if(!clock())return;let guard=0;
      if(command&&command.at<=time+1e-15){const c=command;command=null;sdio[12]&=~0x400;
        if(!sdOptions&&c.wait){sdio[52]|=4;}else if(!c.wait){sdio[52]|=128;if(sdOptions)response(c.index,c.arg);}
        else{const result=response(c.index,c.arg);sdio[16]=c.index;
          if(result.long)result.long.forEach((v,i)=>sdio[20+i*4]=v>>>0);else sdio[20]=result.value;
          sdio[52]|=64;if(result.data)startData(result.data,result.input??true,c.at);}
      }
      while(transfer&&transfer.next<=time+1e-15){if(++guard>100000)throw new Error('SDIO transfer budget exceeded');const t=transfer;
        if(t.next>=t.deadline){sdio[52]|=8;transfer=null;sdState=4;break;}
        if(t.input){if(fifo.length===32){sdio[52]|=32;transfer=null;break;}let word=0;for(let k=0;k<4&&t.offset<t.length;k++,t.offset++)word|=byteAt(t,t.offset)<<(k*8);fifo.push(word>>>0);}
        else{if(!fifo.length){sdio[52]|=16;transfer=null;break;}const word=fifo.shift();
          if(sdOptions.readOnly){sdio[52]|=16;transfer=null;break;}
          for(let k=0;k<4&&t.offset<t.length;k++,t.offset++){const block=t.payload.block+Math.floor(t.offset/512);if(block>=sdOptions.blocks){sdio[52]|=8;transfer=null;break;}
            let data=cards.get(block);if(!data){data=new Uint8Array(512);data.fill(255);cards.set(block,data);}data[t.offset%512]=(word>>>(k*8))&255;}
        }
        sdio[48]=t.length-t.offset;if(t.offset%blockSize===0)sdio[52]|=0x400;
        if(t.offset>=t.length)completeData();else if(transfer)t.next+=wordTime();flags();
      }flags();
    }
    function memory(address,size,writeValue){if(!env.enabled('ahb3',0))return null;
      const region=memories.find(m=>address>=m.base&&address+size<=m.base+m.bytes);if(!region)return null;
      if(region.type==='sram'&&!(fmc[(region.bank-1)*8]&1))throw new Error('FMC SRAM bank is disabled');
      if(region.type==='sram'&&writeValue!==undefined&&!(fmc[(region.bank-1)*8]&4096))return {value:0};
      if(region.type==='sdram'&&(!region.initialized||region.mode))throw new Error('FMC SDRAM is uninitialized or in low-power mode');
      if(writeValue!==undefined&&region.type==='sdram'&&(fmc[0x140+(region.bank-1)*4]&512))return {value:0};
      let value=0;
      for(let i=0;i<size;i++){const offset=address-region.base+i,page=offset>>>12,index=offset&4095;
        let data=region.pages.get(page);
        if(writeValue!==undefined){if(!data){data=new Uint8Array(4096);region.pages.set(page,data);}data[index]=(writeValue>>>(i*8))&255;}
        else value|=(data?.[index]??0)<<(i*8);
      }return {value:value>>>0};
    }
    return {memory,advance,flags,resetAll:reset,resumeClocks(delta){if(command)command.at+=delta;if(transfer){transfer.next+=delta;transfer.deadline+=delta;}},next:()=>Math.min(command?.at??Infinity,transfer?.next??Infinity),
      reset(bus,mask){if(bus==='apb2'&&(mask&2048)){command=transfer=null;fifo=[];sdio.pending=null;for(const key of Object.keys(sdio))sdio[key]=0;}
        if(bus==='ahb3'&&(mask&1)){for(const m of memories){m.initialized=m.type!=='sdram';m.mode=0;}for(let n=0;n<4;n++)fmc[n*8]=0x30db;}},
      read(address){if(address>=0xa0000000&&address<0xa0000160)return {value:env.enabled('ahb3',0)?fmc[address-0xa0000000]??0:0};
        if(address<0x40012c00||address>0x40012cfc)return null;if(!env.enabled('apb2',11))return {value:0};const o=address-0x40012c00;advance(env.now());
        if(o>=0x80){const value=fifo.shift()??0;flags();return {value};}return {value:o===52?status():o===72?fifo.length:sdio[o]??0};},
      write(address,value,mask){if(address>=0xa0000000&&address<0xa0000160){if(!env.enabled('ahb3',0))return true;const o=address-0xa0000000;fmc[o]=merge(fmc[o]??0,value,mask);
          if(o===0x150){const mode=value&7;for(const m of memories)if(m.type==='sdram'&&(value&(m.bank===1?16:8))){if(mode===4)m.initialized=true;m.mode=mode===5?1:mode===6?2:0;}fmc[0x158]=memories.reduce((v,m)=>m.type==='sdram'?v|(m.mode<<((m.bank-1)*2+1)):v,0);}
          if(o===0x154&&value&1)fmc[0x158]&=~1;return true;}
        if(address<0x40012c00||address>0x40012cfc)return false;if(!env.enabled('apb2',11))return true;const o=address-0x40012c00;
        if(o>=0x80){if(fifo.length<32)fifo.push(value>>>0);else sdio[52]|=16;flags();return true;}
        if(o===56)sdio[52]&=~(value&mask&0x7ff);else if(![16,20,24,28,32,48,52,72].includes(o))sdio[o]=merge(sdio[o]??0,value,mask);
        if(o===12&&(value&0x400)&&clock())command={index:value&63,arg:sdio[8],wait:(value>>>6)&3,at:env.now()+((value&0xc0)?ready()?48:64:48)/frequency()};
        if(o===44&&(value&1)&&sdio.pending){const p=sdio.pending;sdio.pending=null;startData(p.payload,p.input,env.now());}flags();return true;},
      presentation:()=>({sdio:{attached:!!sdOptions,state:sdState,blocks:sdOptions?.blocks??0},fmc:memories.map(m=>({type:m.type,bank:m.bank,bytes:m.bytes,initialized:m.initialized}))})};
  };
})(globalThis);
