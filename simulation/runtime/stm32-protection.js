/* ARMv7-M MPU and configurable fault status. CPU accesses use this adapter;
 * DMA/debugger accesses deliberately do not inherit CPU privilege/MPU checks.
 * SPDX-License-Identifier: GPL-3.0-or-later */
(function(global){
  'use strict';
  const merge=(a,b,m)=>((a&~m)|(b&m))>>>0;
  global.createSTM32Protection=function(env){
    let control=0,selected=0;const regions=Array.from({length:8},()=>({base:0,attributes:0}));
    const status={0x28:0,0x2c:0,0x30:0,0x34:0,0x38:0,0x3c:0};
    function fault(kind,flags,address){const error=new Error('Cortex-M '+kind+' fault at 0x'+(address>>>0).toString(16));error.cortexFault={kind,flags,address:address>>>0};throw error;}
    function check(address,size,write,execute,privileged,exception){
      if(!env.f4||!(control&1)||exception<4&&exception>0&&!(control&2))return;
      // Unaligned transfers may straddle a higher-priority region or a disabled
      // subregion. Resolve each byte instead of falling back to a larger region.
      if(size>1){for(let i=0;i<size;i++)check(address+i,1,write,execute,privileged,exception);return;}
      if(address>=0xe0000000&&address<0xe0100000&&privileged)return;
      let region=null;
      for(let i=7;i>=0;i--){const r=regions[i],a=r.attributes;if(!(a&1))continue;const n=(a>>>1)&31;if(n<4)continue;
        const bytes=2**(n+1),start=Math.floor(r.base/bytes)*bytes;
        if(address<start||address+size>start+bytes)continue;
        if(bytes>=256){const first=Math.floor((address-start)/(bytes/8)),last=Math.floor((address+size-1-start)/(bytes/8));let disabled=false;
          for(let j=first;j<=last;j++)if(a&(1<<(8+j)))disabled=true;if(disabled)continue;}
        region=r;break;
      }
      if(!region){if(privileged&&(control&4))return;fault('memory',execute?1:0x82,address);}
      const attributes=region.attributes,ap=(attributes>>>24)&7;
      const readAllowed=privileged?[false,true,true,true,false,true,true,false][ap]:[false,false,true,true,false,false,true,false][ap];
      const writeAllowed=privileged?[false,true,true,true,false,false,false,false][ap]:ap===3;
      if(!readAllowed||write&&!writeAllowed||execute&&(attributes&0x10000000))fault('memory',execute?1:0x82,address);
    }
    return {check,enabled:()=>!!(control&1),fault,
      record(error,enabled){const f=error.cortexFault;if(!f)return 0;
        status[0x28]|=f.flags;if(f.kind==='memory')status[0x34]=f.address;else if(f.kind==='bus')status[0x38]=f.address;
        const number=f.kind==='memory'?4:f.kind==='bus'?5:6;
        if(enabled&(1<<(number+12)))return number;status[0x2c]|=0x40000000;return 3;},
      read(address){if(address>=0xe000ed28&&address<=0xe000ed3c)return {value:status[address-0xe000ed00]??0};
        if(address>=0xe000ed90&&address<=0xe000edb8){if(!env.f4)return {value:0};const o=address-0xe000ed90;
          if(o===0)return {value:8<<8};if(o===4)return {value:control};if(o===8)return {value:selected};
          const n=o>=20?((selected&~3)+((o-20)>>>3)+1)&7:selected,r=regions[n];return {value:(o&4)?r.base:r.attributes};}return null;},
      write(address,value,mask){if(address>=0xe000ed28&&address<=0xe000ed3c){const off=address-0xe000ed00;
          if([0x28,0x2c,0x30].includes(off))status[off]&=~(value&mask);else status[off]=merge(status[off]??0,value,mask);return true;}
        if(address>=0xe000ed90&&address<=0xe000edb8){if(!env.f4)return true;const o=address-0xe000ed90;
          if(o===4)control=merge(control,value,mask)&7;else if(o===8)selected=merge(selected,value,mask)&7;
          else if(o>=12){let n=o>=20?((selected&~3)+((o-20)>>>3)+1)&7:selected;
            if(o&4){if(value&16){selected=value&7;n=selected;}regions[n].base=merge(regions[n].base,value,mask)&~31;}
            else regions[n].attributes=merge(regions[n].attributes,value,mask);}
          return true;}return false;}};
  };
})(globalThis);
