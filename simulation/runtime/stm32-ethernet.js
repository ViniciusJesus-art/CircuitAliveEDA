/* STM32F427 Ethernet MAC/DMA and transaction-level RMII PHY.
 * Reference: ST RM0090, Ethernet chapter. No host APIs are exposed to firmware.
 * SPDX-License-Identifier: GPL-3.0-or-later */
(function(global) {
  'use strict';
  global.createSTM32Ethernet=function(env) {
    if(!env.f4)return null;
    const BASE=0x40028000,OWN=0x80000000,MAX=1518;
    let regs,tx=0,rx=0,txSuspended=false,link=false,phyAddress=0,mapped={},phy,mdio=Infinity,next=Infinity,received=[],outgoing=[],dropped=0;
    const merge=(old,value,mask)=>((old&~mask)|(value&mask))>>>0;
    const clock=()=>env.enabled('ahb',25);
    const routed=role=>!env.routed||env.routed('ETH',role,mapped[role]);
    const rmii=()=> (!env.ethernetRMII||env.ethernetRMII())&&['refclk','crsdv','rxd0','rxd1','txen','txd0','txd1'].every(routed);
    const fail=message=>{throw new Error('STM32 Ethernet: '+message);};
    const valid=(a,n)=>Number.isInteger(a)&&a>=0x20000000&&n>0&&a+n<=0x20000000+env.profile.sram;
    // Ethernet DMA cannot access CCM, Flash, aliases, or MMIO. Never follow an
    // untrusted descriptor into a peripheral's side-effecting register methods.
    function load(a){if(!valid(a,4)||(a&3))throw new Error('DMA bus fault');return env.readMemory(a,4);}
    function store(a,v){if(!valid(a,4)||(a&3))throw new Error('DMA bus fault');env.writeMemory(a,v>>>0,4);}
    function bytes(a,n){if(!valid(a,n))throw new Error('DMA bus fault');return Array.from({length:n},(_,i)=>env.readMemory(a+i,1));}
    function copy(a,data){if(!valid(a,data.length))throw new Error('DMA bus fault');for(let i=0;i<data.length;i++)env.writeMemory(a+i,data[i],1);}
    function flags(){const s=regs[0x1014]||0,e=regs[0x101c]||0;
      if(s&e&0x4041)regs[0x1014]|=0x10000;
      if(s&e&0x2bba)regs[0x1014]|=0x8000;
      if((regs[0x1014]&e&0x18000)!==0)env.irq(16+61);
    }
    function status(bits){regs[0x1014]=(regs[0x1014]|bits)>>>0;flags();}
    function reset(){regs={0:0x8000,4:0,0x10:0,0x14:0,0x38:0,0x3c:0,0x40:0xffff,0x44:0xffffffff,
      0x100:0,0x10c:0,0x110:0,0x1000:0x2101,0x1014:0,0x1018:0,0x101c:0};
      tx=rx=0;txSuspended=false;next=mdio=Infinity;received=[];outgoing=[];dropped=0;
      phy={0:0x1000,4:0x1e1,18:phyAddress,27:0,30:0};
    }
    function crc32(data){let v=0xffffffff;for(const b of data){v^=b;for(let i=0;i<8;i++)v=(v>>>1)^((v&1)?0xedb88320:0);}return (~v)>>>0;}
    const be16=(b,o)=>(b[o]<<8)|b[o+1];
    function sum(b,start,length,seed=0){for(let i=0;i<length;i+=2)seed+=(b[start+i]<<8)|(i+1<length?b[start+i+1]:0);while(seed>65535)seed=(seed&65535)+(seed>>>16);return seed;}
    function put16(b,o,v){b[o]=v>>>8;b[o+1]=v&255;}
    function ip(b){let start=14,type=be16(b,12);if(type===0x8100){start=18;type=be16(b,16);}
      if(type!==0x800||b.length<start+20||b[start]>>>4!==4)return null;
      const header=(b[start]&15)*4,total=be16(b,start+2);if(header<20||total<header||start+total>b.length)return null;
      return {start,header,total,proto:b[start+9],fragment:!!(be16(b,start+6)&0x3fff)};
    }
    function transportSum(b,p){let seed=p.proto===1?0:p.proto+p.total-p.header;
      if(p.proto!==1)seed=sum(b,p.start+12,8,seed);
      return sum(b,p.start+p.header,p.total-p.header,seed);
    }
    function checksums(b,mode){const p=ip(b);if(!mode||!p)return;
      if(mode===1||mode===3){put16(b,p.start+10,0);put16(b,p.start+10,(~sum(b,p.start,p.header))&65535);}
      if(mode<2||p.fragment)return;
      const offset=p.proto===6?16:p.proto===17?6:p.proto===1?2:-1;
      if(offset<0||p.total-p.header<offset+2)return;
      const at=p.start+p.header+offset;
      // Mode 2 includes the firmware-supplied pseudo-header seed; mode 3
      // calculates the complete pseudo header as the real MAC does.
      if(mode===3)put16(b,at,0);
      const value=(~(mode===3?transportSum(b,p):sum(b,p.start+p.header,p.total-p.header)))&65535;
      put16(b,at,value===0&&p.proto===17?65535:value);
    }
    function accepts(b){const f=regs[4]||0;if(f&0x80000001)return true;
      const broadcast=b.slice(0,6).every(x=>x===255);if(broadcast)return !(f&32);
      const multicast=!!(b[0]&1);if(multicast&&(f&16))return true;
      if(f&(multicast?4:2)){let v=crc32(b.slice(0,6)),reversed=0;for(let i=0;i<32;i++){reversed=(reversed<<1)|(v&1);v>>>=1;}
        const bit=(reversed>>>26)&63;if((regs[bit<32?12:8]||0)&(1<<(bit&31)))return true;}
      let match=false;for(let i=0;i<4;i++){const hi=regs[0x40+8*i]??0,lo=regs[0x44+8*i]??0;if(i&&!(hi&0x80000000))continue;
        if(i&&(hi&0x40000000))fail('source-address filtering is not implemented');
        const mac=[lo&255,(lo>>>8)&255,(lo>>>16)&255,lo>>>24,hi&255,(hi>>>8)&255];
        if(mac.every((v,j)=>v===b[j]||(i&&(hi&(1<<(24+j))))))match=true;}
      return (f&8)?!match:match;
    }
    function following(a,s,c,transmit){const chained=transmit?s&0x100000:c&0x4000,end=transmit?s&0x200000:c&0x8000;
      return chained?load(a+12):end?(regs[transmit?0x1010:0x100c]||0):(a+((regs[0x1000]&128)?32:16)+((regs[0x1000]>>>2)&31)*4)>>>0;
    }
    function transmit(){if(txSuspended||!(regs[0]&8)||!(regs[0x1018]&0x2000)||!env.enabled('ahb',26)||!(regs[0]&0x1000)&&(!link||!rmii()))return;
      for(let frames=0;frames<8&&outgoing.length<32;frames++){
        let a=tx||regs[0x1010],parts=[],data=[],last=0;const seen=new Set();
        for(let count=0;count<128;count++){
          // RM0090: a CPU-owned descriptor suspends TX until a transmit poll
          // demand. Clearing TBU alone must not restart the DMA engine.
          const s=load(a);if(!(s&OWN)){txSuspended=true;status(4);return;}
          if(seen.has(a))throw new Error('Cyclic incomplete TX frame');seen.add(a);
          const c=load(a+4);if(!parts.length&&!(s&0x10000000))throw new Error('Missing TX first segment');
          if(s&0x02000000)fail('PTP transmit timestamps are not implemented');
          const n=c&8191,m=s&0x100000?0:(c>>>16)&8191;
          if(!n&&!m)throw new Error('Empty TX descriptor');
          if(data.length+n+m>MAX)throw new Error('Oversized TX frame');
          if(n)data.push(...bytes(load(a+8),n));if(m)data.push(...bytes(load(a+12),m));
          parts.push([a,s]);last=s;a=following(a,s,c,true);
          if(s&0x20000000)break;
          if(count===127)throw new Error('TX chain limit');
        }
        if(data.length<14)throw new Error('Short TX frame');
        checksums(data,(parts[0][1]>>>22)&3);
        if(!(parts[0][1]&0x04000000))while(data.length<60)data.push(0);
        // Host Ethernet APIs supply frames without FCS. Raw firmware-managed
        // FCS is not silently confused with payload.
        if(parts[0][1]&0x08000000)fail('firmware-supplied TX FCS is not implemented');
        if(regs[0]&0x1000)received.push(data);else outgoing.push({at:env.now(),bytes:data});
        for(const [address,s] of parts)store(address,s&~(OWN|0x1ffff));
        tx=a;regs[0x1048]=tx;regs[0x168]=((regs[0x168]||0)+1)>>>0;
        if(last&0x40000000)status(1);
      }
    }
    function receive(){if(!(regs[0]&4)||!(regs[0x1018]&2)||!env.enabled('ahb',27)||!(regs[0]&0x1000)&&!rmii())return;
      for(let count=0;count<8&&received.length;count++){
        const frame=received.shift();if(!accepts(frame))continue;
        const data=frame.slice();if(!(regs[0]&0x02000000)){const crc=crc32(data);for(let i=0;i<4;i++)data.push((crc>>>(8*i))&255);}
        let a=rx||regs[0x100c],offset=0,parts=[];const seen=new Set();
        while(offset<data.length){
          if(seen.has(a)||parts.length>=128)throw new Error('RX chain limit');seen.add(a);
          const s=load(a),c=load(a+4);if(!(s&OWN)){status(128);dropped++;regs[0x1020]=(regs[0x1020]||0)+1;parts=[];break;}
          const n=c&8191,m=c&0x4000?0:(c>>>16)&8191;if(!n&&!m)throw new Error('Empty RX descriptor');
          const used=Math.min(n+m,data.length-offset);parts.push({a,c,offset,n,used});offset+=used;a=following(a,s,c,false);
        }
        if(!parts.length)continue;
        let errors=0;const p=ip(frame);
        if((regs[0]&1024)&&p){if(sum(frame,p.start,p.header)!==65535)errors|=0x8080;
          if(!p.fragment&&[1,6,17].includes(p.proto)&&!(p.proto===17&&be16(frame,p.start+p.header+6)===0)&&transportSum(frame,p)!==65535)errors|=0x8001;}
        if(errors&&!(regs[0x1018]&0x04000080)){dropped++;continue;}
        for(let i=0;i<parts.length;i++){const d=parts[i],first=Math.min(d.n,d.used);
          if(first)copy(load(d.a+8),data.slice(d.offset,d.offset+first));
          if(first<d.used)copy(load(d.a+12),data.slice(d.offset+first,d.offset+d.used));
          const last=i===parts.length-1;
          store(d.a,errors|0x20|(i===0?512:0)|(last?256|(data.length<<16):0));
          if(regs[0x1000]&128){store(d.a+16,0);store(d.a+24,0);store(d.a+28,0);}
        }
        rx=a;regs[0x104c]=rx;regs[0x1c4]=((regs[0x1c4]||0)+((frame[0]&1)?0:1))>>>0;
        if(!(parts[parts.length-1].c&OWN))status(64);
      }
    }
    function phyRead(r){if(r===0)return phy[0]&~0x8200;
      if(r===1)return 0x7809|(link&&!(phy[0]&0xc00)?0x24:0);
      if(r===2)return 0x0007;if(r===3)return 0xc131; // LAN8742A PHY identifier.
      if(r===5)return link?0x41e1:0;if(r===6)return link?1:0;
      if(r===31)return link?0x1058:0; // 100BASE-TX full duplex, AN complete.
      if(r===18)return (phy[r]&~31)|phyAddress;
      return phy[r]??0;
    }
    function finishMdio(){const m=regs[0x10],address=(m>>>11)&31,r=(m>>>6)&31;
      if(address!==phyAddress||!routed('mdio')||!routed('mdc'))regs[0x14]=65535;
      else if(m&2){if(r===0){phy[0]=regs[0x14]&0x7fff;if(regs[0x14]&0x8000)phy[0]=0x1000;}
        else if([4,18,27,30].includes(r))phy[r]=regs[0x14]&65535;}
      else regs[0x14]=phyRead(r);
      regs[0x10]&=~1;mdio=Infinity;
    }
    function advance(time){if(!clock())return;if(time>=mdio)finishMdio();
      if(time+1e-15<next)return;next=Infinity;
      try{transmit();receive();}catch(e){if(String(e.message).startsWith('STM32 Ethernet:'))throw e;status(0x2000);regs[0x1018]&=~0x2002;}
      if(((regs[0x1018]&0x2000)&&!txSuspended||(regs[0x1018]&2)&&received.length)
          &&!(regs[0x1014]&0x2000))next=time+10e-6;
      flags();
    }
    function exchange(frames,state,accepted){
      if(!Array.isArray(frames)||frames.length>32)fail('invalid input batch');
      link=!!state.connected;phyAddress=state.phyAddress??0;
      mapped=state.pins||{};
      if(!Number.isInteger(phyAddress)||phyAddress<0||phyAddress>31)fail('invalid PHY address');
      for(const b of frames){if(!Array.isArray(b)||b.length<14||b.length>MAX||b.some(x=>!Number.isInteger(x)||x<0||x>255))fail('invalid Ethernet frame');
        if(received.length>=32){dropped++;continue;}if(link)received.push(b.slice());}
      if(frames.length)next=Math.min(next,env.now());
      const ready=[];while(outgoing.length&&outgoing[0].at<=accepted+1e-15&&ready.length<32)ready.push(outgoing.shift());return ready;
    }
    const known=new Set([0,4,8,12,0x10,0x14,0x18,0x1c,0x28,0x2c,0x34,0x38,0x3c,0x40,0x44,0x48,0x4c,0x50,0x54,0x58,0x5c,
      0x100,0x104,0x108,0x10c,0x110,0x14c,0x150,0x168,0x194,0x198,0x1c4,0x200,0x208,
      0x1000,0x1004,0x1008,0x100c,0x1010,0x1014,0x1018,0x101c,0x1020,0x1024,0x1048,0x104c,0x1050,0x1054]);
    function read(address){if(address<BASE||address>=BASE+0x2000)return null;const o=address-BASE;
      if(!known.has(o))fail('unsupported register read 0x'+address.toString(16));if(!clock())return {value:0};
      advance(env.now());return {value:(regs[o]??0)>>>0};
    }
    function write(address,value,mask){if(address<BASE||address>=BASE+0x2000)return false;const o=address-BASE;
      if(!known.has(o))fail('unsupported register write 0x'+address.toString(16));if(!clock())return true;
      const v=merge(regs[o]||0,value,mask);
      if(o===0x1014)regs[o]&=~(value&mask&0x1e7ff);
      else if(o===0x1000){if(v&1){reset();regs[0x1000]&=~1;}else regs[o]=v;}
      else if(o===0x10){regs[o]=v;if(v&1)mdio=env.now()+64/2.5e6;}
      else if(o===0x1010){regs[o]=v&~3;tx=regs[o];}
      else if(o===0x100c){regs[o]=v&~3;rx=regs[o];}
      else if(o===0x1004||o===0x1008){regs[0x1014]&=~(o===0x1004?4:128);if(o===0x1004)txSuspended=false;}
      else if(o===0x1018){if((v&0x2000)&&!(regs[o]&0x2000))txSuspended=false;regs[o]=v&~0x100000;}
      else if(o===0x100){regs[o]=v&~1;if(v&1){regs[0x168]=regs[0x1c4]=0;}}
      else if(o===0x28&&v)fail('power management/wake-on-LAN is not implemented');
      else if(o===4&&(v&0x300))fail('source address filtering is not implemented');
      else if(![0x34,0x38,0x104,0x108,0x1020,0x1048,0x104c,0x1050,0x1054].includes(o))regs[o]=v;
      next=Math.min(next,env.now()+1e-6);flags();return true;
    }
    reset();return {read,write,advance,reset,exchange,flags,next:()=>clock()?Math.min(next,mdio):Infinity,
      presentation:()=>({link,phyAddress,txDescriptor:tx>>>0,rxDescriptor:rx>>>0,queuedTx:outgoing.length,queuedRx:received.length,dropped})};
  };
})(globalThis);
