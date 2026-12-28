/* STM32 Flash controller, CRC, watchdogs and backup-domain clocks.
 * SPDX-License-Identifier: GPL-3.0-or-later */
(function(global) {
  'use strict';
  const merge=(a,b,m)=>((a&~m)|(b&m))>>>0,bcd=n=>((Math.floor(n/10)<<4)|(n%10)),unbcd=n=>(n&15)+10*((n>>4)&15);
  global.createSTM32System=function(env,retained) {
    const f4=env.f4,options=env.options||{},flash=env.flashData(),base=env.profile.flashControl;
    let crc=0xffffffff,idr=0,key=0,optionKey=0,optionUnlocked=false,operation=null,pair=null;
    const optionData=retained?.optionData?Array.from(retained.optionData):f4?[0x0fffaaec,0x0fff0000]:[0xa5,255,255,255,255,255,255,255];
    const loadedOptions=optionData.slice();
    const fr={0:0,4:0,8:0,12:0,16:f4?0x80000000:0x80,20:f4?optionData[0]|1:0,24:f4?optionData[1]:0,28:0};
    const iwdg={running:!!retained?.iwdgRunning,unlocked:false,prescaler:0,reload:4095,deadline:Infinity,update:0};
    const wwdg={r:{0:0x7f,4:0x7f,8:0},running:false,next:Infinity};
    const rtc=retained?.rtc||{r:f4?{0:0,4:0x0000c101,8:0,12:7,16:0x007f00ff,20:65535,24:0,28:0,32:0,40:255}: {0:0,4:0x28,8:0,12:32767,16:0,20:32767,24:0,28:0,32:65535,36:65535},
      counter:0,fraction:0,last:env.now(),unlocked:false,key:0,backup:Object.create(null),wakeup:Infinity,alarmLatch:[false,false]};
    function flashFlags(){const cr=fr[16],sr=fr[12];if(f4?!!((sr&1)&&(cr&0x1000000)||(sr&0xf2)&&(cr&0x2000000)):!!((sr&32)&&(cr&0x1000)||(sr&20)&&(cr&0x400)))env.irq(20);}
    function flashError(protection=false){fr[12]|=f4?(protection?16:128):(protection?16:4);flashFlags();}
    function schedule(start,end,data,time){if(operation){flashError();return false;}fr[12]|=f4?65536:1;
      operation={start,end,data,time};return true;}
    function readProtection(data=loadedOptions){const value=f4?(data[0]>>>8)&255:data[0];return value===(f4?0xaa:0xa5)?0:f4&&value===0xcc?2:1;}
    function protectedRange(start,end){if(f4){for(let n=0;n<28;n++){if(n%16>11)continue;const range=sector(n);
          if(range&&start<range[1]&&end>range[0]&&!(loadedOptions[n>=16?1:0]&(1<<(16+n%16))))return true;}}
      else{const wrp=(loadedOptions[4]|loadedOptions[5]<<8|loadedOptions[6]<<16|loadedOptions[7]<<24)>>>0;
        for(let page=Math.floor(start/4096);page<Math.ceil(end/4096);page++)if(!(wrp&(1<<Math.min(31,page))))return true;}return false;}
    function optionOperation(data){if(readProtection()===2){flashError(true);return;}
      if(schedule(0,0,null,env.now()+(options.flashEraseSeconds??.02)))operation.options=data;}
    function sector(number){const bank=number>=16?1:0,index=number-bank*16;if(index>11||bank===1&&flash.length<=1048576)return null;
      const start=bank*1048576+(index<4?index*16384:index===4?65536:131072+(index-5)*131072),size=index<4?16384:index===4?65536:131072;
      return start+size<=flash.length?[start,start+size]:null;}
    function erase(){const cr=fr[16],locked=!!(cr&(f4?0x80000000:128));if(locked){flashError(true);return;}
      let range;if(f4&&(cr&0x8004)){if((cr&0x8000)&&flash.length<=1048576){flashError();return;}
        range=[cr&4?0:1048576,cr&0x8000?flash.length:Math.min(flash.length,1048576)];}
      else if(!f4&&(cr&4))range=[0,flash.length];else if(cr&2)range=f4?sector((cr>>3)&31):[fr[20]-0x08000000,(fr[20]-0x08000000)+1024];
      if(!range||range[0]<0||range[0]%1024||range[1]>flash.length){flashError();return;}
      if(protectedRange(...range)){flashError(true);return;}
      schedule(range[0],range[1],null,env.now()+(options.flashEraseSeconds??.02));fr[16]&=~(f4?65536:64);
    }
    function program(address,value,size){const cr=fr[16],offset=address-0x08000000,expected=f4?1<<((cr>>8)&3):2;
      if((cr&(f4?0x80000000:128))||!(cr&1)){flashError(true);return;}
      if(protectedRange(offset,offset+size)){flashError(true);return;}
      if(operation){flashError();return;}
      if(expected===8&&size===4){if(!pair){if(offset&7){flashError();return;}pair={offset,value};return;}
        if(offset!==pair.offset+4){pair=null;flashError();return;}const bytes=[];for(const v of [pair.value,value])for(let i=0;i<4;i++)bytes.push((v>>>(8*i))&255);
        const start=pair.offset;pair=null;if(bytes.some((b,i)=>b&~flash[start+i])){flashError();return;}schedule(start,start+8,bytes,env.now()+(options.flashProgramSeconds??40e-6));return;}
      if(size!==expected||(offset&(size-1))||offset<0||offset+size>flash.length){flashError();return;}
      const bytes=Array.from({length:size},(_,i)=>(value>>>(i*8))&255);if(bytes.some((b,i)=>b&~flash[offset+i])){flashError();return;}
      schedule(offset,offset+size,bytes,env.now()+(options.flashProgramSeconds??40e-6));
    }
    function lsi(){return options.lsiHz??(f4?32000:40000);}
    function reloadIWDG(time){iwdg.deadline=time+(iwdg.reload+1)*(4<<Math.min(6,iwdg.prescaler))/lsi();}
    function wwdgTick(){return 4096*(1<<((wwdg.r[4]>>7)&3))/env.frequency('apb1');}
    function rtcClock(){const b=env.rcc('backup'),source=(b>>8)&3;if(!(b&0x8000))return 0;
      return source===1?32768:source===2?lsi():source===3?env.hseHz/(f4?Math.max(2,(env.rcc('cfgr')>>16)&31):128):0;}
    function rtcPeriod(){const clock=rtcClock();if(!clock)return Infinity;return f4?(((rtc.r[16]>>16)&127)+1)*((rtc.r[16]&32767)+1)/clock:((((rtc.r[8]&15)<<16)|(rtc.r[12]&65535))+1)/clock;}
    function rtcFlags(){if(f4){if((rtc.r[12]&0x100)&&(rtc.r[8]&0x1000)||(rtc.r[12]&0x200)&&(rtc.r[8]&0x2000))env.exti(17);
        if((rtc.r[12]&0x400)&&(rtc.r[8]&0x4000))env.exti(22);}
      else{if(rtc.r[0]&rtc.r[4]&7)env.irq(19);if((rtc.r[0]&2)&&(rtc.r[4]&2))env.exti(17);}}
    function nextDate(){const dr=rtc.r[4],year=2000+unbcd((dr>>16)&255),month=unbcd((dr>>8)&31),day=unbcd(dr&63),weekday=((dr>>13)&7)%7+1;
      const leap=year%4===0&&(year%100!==0||year%400===0),days=[31,leap?29:28,31,30,31,30,31,31,30,31,30,31];let y=year,m=month,d=day+1;
      if(d>(days[m-1]||31)){d=1;if(++m>12){m=1;y++;}}rtc.r[4]=(bcd(y%100)<<16)|(weekday<<13)|(bcd(m)<<8)|bcd(d);}
    function alarmMatches(value){const tr=rtc.r[0],dr=rtc.r[4];return ((value&128)||((value&127)===(tr&127)))
      &&((value&0x8000)||((value&0x7f00)===(tr&0x7f00)))&&((value&0x800000)||((value&0x7f0000)===(tr&0x7f0000)))
      &&((value&0x80000000)||((value&0x40000000)?((value>>24)&15)===((dr>>13)&7):((value>>24)&63)===(dr&63)));}
    function second(){if(f4){const tr=rtc.r[0],format12=!!(rtc.r[8]&64);let hours=unbcd((tr>>16)&63),minutes=unbcd((tr>>8)&127),seconds=unbcd(tr&127)+1,pm=!!(tr&0x400000);
        if(seconds>=60){seconds=0;if(++minutes>=60){minutes=0;if(format12){if(hours===11){hours=12;pm=!pm;if(!pm)nextDate();}else hours=hours===12?1:hours+1;}else if(++hours>=24){hours=0;nextDate();}}}
        rtc.r[0]=(bcd(hours)<<16)|(pm?0x400000:0)|(bcd(minutes)<<8)|bcd(seconds);rtc.r[12]|=16;
        for(let i=0;i<2;i++){const matches=!!(rtc.r[8]&(0x100<<i))&&alarmMatches(rtc.r[28+i*4]);if(matches&&!rtc.alarmLatch[i])rtc.r[12]|=0x100<<i;rtc.alarmLatch[i]=matches;}
      }else{rtc.counter=(rtc.counter+1)>>>0;rtc.r[4]|=1;if(!rtc.counter)rtc.r[4]|=4;const alarm=((rtc.r[32]&65535)*65536+(rtc.r[36]&65535))>>>0;if(rtc.counter===alarm)rtc.r[4]|=2;}
      rtcFlags();}
    function advance(time){
      if(operation&&operation.time<=time+1e-15){if(operation.options){
          if(readProtection(optionData)===1&&readProtection(operation.options)===0)flash.fill(255);
          optionData.splice(0,optionData.length,...operation.options);if(f4){fr[20]&=~2;}}
        else if(operation.data)flash.set(operation.data,operation.start);else flash.fill(255,operation.start,operation.end);
        fr[12]=(fr[12]&~(f4?65536:1))|(f4?1:32);operation=null;flashFlags();}
      if(env.powered()){
        if(iwdg.running&&iwdg.deadline<=time+1e-15){iwdg.deadline=Infinity;env.reset(0x20000000);}
        let guard=0;while(env.enabled('apb1',11)&&wwdg.running&&wwdg.next<=time+1e-15){if(++guard>100000)throw new Error('WWDG event budget exceeded');
          const count=(wwdg.r[0]&127)-1;wwdg.r[0]=128|count;wwdg.next+=wwdgTick();if(count===64){wwdg.r[8]|=1;if(wwdg.r[4]&512)env.irq(16);}
          if(count<64){wwdg.running=false;wwdg.next=Infinity;env.reset(0x40000000);break;}}
      }
      const period=rtcPeriod(),run=!(rtc.r[f4?12:4]&(f4?128:16));
      if(run&&Number.isFinite(period)&&(env.powered()||env.voltage('VBAT')>1.5)){
        const elapsed=(time-rtc.last)/period+rtc.fraction,count=Math.floor(elapsed+1e-10);rtc.fraction=elapsed-count;
        if(count>100000)throw new Error('RTC elapsed-time budget exceeded');for(let i=0;i<count;i++)second();
      }rtc.last=time;
      if(f4&&rtc.wakeup<=time+1e-15){rtc.r[12]|=0x400;rtcFlags();rtc.wakeup=time+wakeupPeriod();}
    }
    function wakeupPeriod(){const select=rtc.r[8]&7,clock=rtcClock(),ticks=(rtc.r[20]&65535)+1+(select===6?65536:0);
      return select<4?ticks*(16>>select)/clock:ticks*rtcPeriod();}
    function readRTC(off){if(f4){if(off===40)return Math.max(0,(rtc.r[16]&32767)-Math.floor(rtc.fraction*((rtc.r[16]&32767)+1)));
        if(off>=80&&off<208)return rtc.backup[off]??0;return rtc.r[off]??0;}
      if(off===24)return rtc.counter>>>16;if(off===28)return rtc.counter&65535;
      if(off===16||off===20){const div=Math.max(0,(((rtc.r[8]&15)<<16)|(rtc.r[12]&65535))-Math.floor(rtc.fraction*((((rtc.r[8]&15)<<16)|(rtc.r[12]&65535))+1)));return off===16?div>>>16:div&65535;}
      return rtc.r[off]??0;}
    function writeRTC(off,value,mask){if(f4){if(off===36){if(value===0xca)rtc.key=1;else if(value===0x53&&rtc.key===1){rtc.unlocked=true;rtc.key=0;}else{rtc.key=0;rtc.unlocked=false;}return;}
        if(off>=80&&off<208){if(env.backupWritable())rtc.backup[off]=merge(rtc.backup[off]??0,value,mask);return;}
        if(!rtc.unlocked||!env.backupWritable())return;
        if(off===12){const init=!!(value&128);rtc.r[12]=(rtc.r[12]&(value|~mask)&~0xc0)|(init?0xc0:0)|32|7;return;}
        if((off===0||off===4||off===16)&&!(rtc.r[12]&128))return;
        rtc.r[off]=merge(rtc.r[off]??0,value,mask);if(off===8){if(value&0x400)rtc.wakeup=env.now()+wakeupPeriod();else rtc.wakeup=Infinity;}rtcFlags();
      }else{
        if(!env.backupWritable())return;
        if(off===4){rtc.r[4]=(rtc.r[4]&(value|~mask)&7)|(value&16)|0x28;return;}
        if(off===0){rtc.r[0]=value&7;rtcFlags();return;}
        if(!(rtc.r[4]&16))return;rtc.r[off]=value&65535;
        if(off===24)rtc.counter=((value&65535)*65536+(rtc.counter&65535))>>>0;if(off===28)rtc.counter=((rtc.counter&0xffff0000)|(value&65535))>>>0;
      }}
    if(!(f4?loadedOptions[0]&32:loadedOptions[1]&1))iwdg.running=true;
    if(iwdg.running)reloadIWDG(env.now());
    return {program,advance,readProtected:()=>readProtection()>0,
      resetsOnSleep:standby=>!(f4?loadedOptions[0]&(standby?128:64):loadedOptions[1]&(standby?4:2)),
      optionMemory(address,size,value){if(f4||address<0x1ffff800||address+size>0x1ffff810)return null;
        const offset=address-0x1ffff800;
        if(value===undefined){let result=0;for(let i=0;i<size;i++){const n=(offset+i)>>>1,v=optionData[n];result|=((offset+i)&1?~v&255:v)<<(i*8);}return {value:result>>>0};}
        if(!optionUnlocked||!(fr[16]&16)){flashError(true);return {value:0};}
        if(size!==2||(offset&1)){flashError();return {value:0};}
        const next=optionData.slice();next[offset>>>1]=value&255;optionOperation(next);return {value:0};},
      retain:()=>({rtc,iwdgRunning:iwdg.running,optionData:optionData.slice()}),busyUntil:()=>operation?.time??Infinity,
      resumeClocks:delta=>{if(Number.isFinite(wwdg.next))wwdg.next+=delta;},
      interrupts(){flashFlags();rtcFlags();if((wwdg.r[8]&1)&&(wwdg.r[4]&512))env.irq(16);},
      resetBackup(){rtc.counter=0;rtc.fraction=0;rtc.last=env.now();rtc.unlocked=false;rtc.key=0;rtc.backup=Object.create(null);rtc.wakeup=Infinity;
        rtc.r=f4?{0:0,4:0x0000c101,8:0,12:7,16:0x007f00ff,20:65535,24:0,28:0,32:0,40:255}:{0:0,4:0x28,8:0,12:32767,16:0,20:32767,24:0,28:0,32:65535,36:65535};},
      stalls(address){const offset=address<flash.length?address:address-0x08000000;return !!operation&&offset>=0&&offset<flash.length&&(!f4||Math.floor(offset/1048576)>=Math.floor(operation.start/1048576)&&Math.floor(offset/1048576)<=Math.floor((operation.end-1)/1048576));},
      next:()=>Math.min(operation?.time??Infinity,iwdg.deadline,env.enabled('apb1',11)?wwdg.next:Infinity,Number.isFinite(rtcPeriod())&&!(rtc.r[f4?12:4]&(f4?128:16))?rtc.last+(1-rtc.fraction)*rtcPeriod():Infinity,rtc.wakeup),
      read(address){if(address>=base&&address<base+(f4?28:36)){const off=address-base;
          if(!f4&&off===28)return {value:(readProtection()?2:0)|((loadedOptions[1]&7)<<2)|(loadedOptions[2]<<10)|(loadedOptions[3]<<18)};
          if(!f4&&off===32)return {value:(loadedOptions[4]|loadedOptions[5]<<8|loadedOptions[6]<<16|loadedOptions[7]<<24)>>>0};
          return {value:fr[off]??0};}
        if(address>=0x40023000&&address<=0x40023008)return {value:env.enabled('ahb',f4?12:6)?address===0x40023000?crc:address===0x40023004?idr:0:0};
        if(address>=0x40003000&&address<0x40003010){const off=address-0x40003000;return {value:off===4?iwdg.prescaler:off===8?iwdg.reload:off===12&&iwdg.update>env.now()?3:0};}
        if(address>=0x40002c00&&address<0x40002c0c)return {value:wwdg.r[address-0x40002c00]};
        if(address>=0x40002800&&address<0x40002800+(f4?208:40)){advance(env.now());return {value:readRTC(address-0x40002800)};}
        if(!f4&&address>=0x40006c04&&address<=0x40006c28)return {value:rtc.backup[address]??0};return null;},
      write(address,value,mask){if(address>=base&&address<base+(f4?28:36)){const off=address-base;
          if(off===4){if(value===0x45670123)key=1;else if(value===0xcdef89ab&&key===1){fr[16]&=~(f4?0x80000000:128);key=0;}else key=0;return true;}
          if(off===8){const first=f4?0x08192a3b:0x45670123,second=f4?0x4c5d6e7f:0xcdef89ab;
            if(value===first)optionKey=1;else if(value===second&&optionKey===1&&readProtection()!==2){optionUnlocked=true;optionKey=0;if(f4)fr[20]&=~1;else fr[16]|=512;}else optionKey=0;return true;}
          if(off===12){fr[12]&=~(value&mask&~(f4?65536:1));return true;}
          if(off===16){if(fr[16]&(f4?0x80000000:128))return true;
            fr[16]=merge(fr[16],value,mask);if(!f4){if(!(fr[16]&512))optionUnlocked=false;else if(!optionUnlocked)fr[16]&=~512;}
            if(value&(f4?65536:64)){if(!f4&&(value&32)){if(optionUnlocked)optionOperation(Array(8).fill(255));else flashError(true);fr[16]&=~64;}else erase();}return true;}
          if(f4&&(off===20||off===24)){if(!optionUnlocked)return true;
            const next=merge(fr[off],value,mask);
            if(off===20&&(next&0xc0000010)!==(loadedOptions[0]&0xc0000010))throw new Error('Flash PCROP/dual-bank boot and 1 MiB bank-layout switching are not implemented');
            fr[off]=next;if(off===20){if(next&1)optionUnlocked=false;if(next&2)optionOperation([next&~3,fr[24]]);}return true;}
          if(!f4&&(off===28||off===32))return true;fr[off]=merge(fr[off]??0,value,mask);return true;}
        if(address>=0x40023000&&address<=0x40023008){if(!env.enabled('ahb',f4?12:6))return true;
          if(address===0x40023008){if(value&1)crc=0xffffffff;}else if(address===0x40023004)idr=value&255;
          else{if(mask!==0xffffffff)throw new Error('STM32 CRC data requires a 32-bit write');crc=(crc^value)>>>0;for(let bit=0;bit<32;bit++)crc=((crc<<1)^((crc&0x80000000)?0x04c11db7:0))>>>0;}return true;}
        if(address>=0x40003000&&address<0x40003010){const off=address-0x40003000;
          if(off===0){if(value===0x5555)iwdg.unlocked=true;if(value===0xcccc){iwdg.running=true;reloadIWDG(env.now());}if(value===0xaaaa&&iwdg.running)reloadIWDG(env.now());}
          else if(iwdg.unlocked&&(off===4||off===8)){if(off===4)iwdg.prescaler=value&7;else iwdg.reload=value&4095;iwdg.update=env.now()+5/lsi();}return true;}
        if(address>=0x40002c00&&address<0x40002c0c){if(!env.enabled('apb1',11))return true;const off=address-0x40002c00;
          if(off===0){if(wwdg.running&&(wwdg.r[0]&127)>(wwdg.r[4]&127))env.reset(0x40000000);
            wwdg.r[0]=(value&255)|(wwdg.running?128:0);if(value&128){wwdg.running=true;wwdg.next=env.now()+wwdgTick();}if(wwdg.running&&(value&127)<64)env.reset(0x40000000);}
          else if(off===8)wwdg.r[8]&=value;else wwdg.r[off]=value&0x3ff;return true;}
        if(address>=0x40002800&&address<0x40002800+(f4?208:40)){writeRTC(address-0x40002800,value,mask);return true;}
        if(!f4&&address>=0x40006c04&&address<=0x40006c28){if(env.backupWritable())rtc.backup[address]=value&65535;return true;}return false;}};
  };
})(globalThis);
