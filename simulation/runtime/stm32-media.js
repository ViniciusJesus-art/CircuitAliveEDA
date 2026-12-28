/* F427 DMA2D, DCMI and SAI functional controllers. Registers and IRQ numbers
 * follow RM0090. External serial/camera input comes from resolved pads.
 * SPDX-License-Identifier: GPL-3.0-or-later */
(function(global){
  'use strict';
  const merge=(a,b,m)=>((a&~m)|(b&m))>>>0;
  const sizes=[4,3,2,2,2,1,1,2,.5,1,.5];
  global.createSTM32Media=function(env){
    if(!env.f4)return {read:()=>null,write:()=>false,advance(){},sample(){},next:()=>Infinity,reset(){},flags(){},units:[]};
    let gpu,job=null,clutJob=null,cluts=[new Uint32Array(256),new Uint32Array(256)];
    let camera,cameraFIFO=[],pixelWord=0,pixelBits=0,x=0,y=0,lastPixel=false,lastHS=false,lastVS=false,embedded=[],embeddedLine=false,embeddedFrame=false;
    function resetGPU(){gpu={};for(let o=0;o<0x50;o+=4)gpu[o]=0;job=clutJob=null;cluts=[new Uint32Array(256),new Uint32Array(256)];}
    function resetCamera(){camera={};for(let o=0;o<=0x28;o+=4)camera[o]=0;cameraFIFO=[];pixelWord=pixelBits=x=y=0;lastPixel=lastHS=lastVS=false;embedded=[];embeddedLine=embeddedFrame=false;}
    resetGPU();resetCamera();
    function busAddress(a){a>>>=0;if(a>=0x10000000&&a<0x10010000)throw new Error('DMA2D cannot access CCM');return a;}
    const readByte=a=>env.readMemory(busAddress(a),1),writeByte=(a,v)=>env.writeMemory(busAddress(a),v&255,1);
    function raw(a,n){if(a>=0x10000000&&a<0x10010000)throw new Error('DMA2D cannot access CCM');let v=0;for(let i=0;i<n;i++)v|=readByte(a+i)<<(8*i);return v>>>0;}
    function color(a,index,format,foreground){const size=sizes[format];if(size===undefined)throw new Error('Invalid DMA2D pixel format');
      const address=a+Math.floor(index*size),v=raw(address,Math.ceil(size)),alpha=(gpu[foreground?0x1c:0x24]>>>24)&255;
      let c;
      if(format===0)c=v;else if(format===1)c=0xff000000|v;
      else if(format===2)c=0xff000000|Math.round(((v>>>11)&31)*255/31)<<16|Math.round(((v>>>5)&63)*255/63)<<8|Math.round((v&31)*255/31);
      else if(format===3)c=(v&0x8000?0xff000000:0)|Math.round(((v>>>10)&31)*255/31)<<16|Math.round(((v>>>5)&31)*255/31)<<8|Math.round((v&31)*255/31);
      else if(format===4)c=((v>>>12)*17)<<24|(((v>>>8)&15)*17)<<16|(((v>>>4)&15)*17)<<8|(v&15)*17;
      else if([5,6,7,8].includes(format)){const palette=cluts[foreground?0:1],n=format===5?v&255:format===6?v&15:format===7?v&255:(v>>>((index&1)?0:4))&15;
        c=palette[n];if(format===6)c=(c&0xffffff)|((v>>>4)*17<<24);if(format===7)c=(c&0xffffff)|((v>>>8)<<24);}
      else{const value=format===9?v&255:((v>>>((index&1)?0:4))&15)*17;c=(gpu[foreground?0x20:0x28]&0xffffff)|(value<<24);}
      const mode=(gpu[foreground?0x1c:0x24]>>>16)&3;
      if(mode===1)c=(c&0xffffff)|(alpha<<24);else if(mode===2)c=(c&0xffffff)|(Math.round((c>>>24)*alpha/255)<<24);
      return c>>>0;
    }
    function blend(f,b){const af=f>>>24,ab=b>>>24,alpha=af+ab*(255-af)/255;let result=Math.round(alpha)<<24;
      for(let shift=0;shift<=16;shift+=8){const value=alpha?(((f>>>shift)&255)*af+((b>>>shift)&255)*ab*(255-af)/255)/alpha:0;result|=Math.round(value)<<shift;}return result>>>0;}
    function output(a,c,format){let v=c,size=sizes[format];if(format>4)throw new Error('Invalid DMA2D output format');
      if(format===2)v=(((c>>>19)&31)<<11)|(((c>>>10)&63)<<5)|((c>>>3)&31);
      if(format===3)v=((c>>>31)<<15)|(((c>>>19)&31)<<10)|(((c>>>11)&31)<<5)|((c>>>3)&31);
      if(format===4)v=(((c>>>28)&15)<<12)|(((c>>>20)&15)<<8)|(((c>>>12)&15)<<4)|((c>>>4)&15);
      for(let i=0;i<size;i++)writeByte(a+i,v>>>(i*8));
    }
    function gpuFlags(){if((gpu[4]&((gpu[0]>>>8)&63)))env.irq(106);}
    function startGPU(){const width=(gpu[0x44]>>>16)&0x3fff,height=gpu[0x44]&65535;
      if(job||!width||!height||(gpu[0x34]&7)>4){gpu[4]|=32;gpu[0]&=~1;gpuFlags();return;}
      job={width,height,x:0,y:0,next:env.now()+1/env.frequency('ahb'),fg:gpu[12],bg:gpu[20],out:gpu[60]};
    }
    function advanceGPU(time){if(!env.enabled('ahb',23)||gpu[0]&2)return;let budget=0;
      if(clutJob&&clutJob.next<=time+1e-15){const c=clutJob;
        try{for(let i=0;i<c.count;i++)cluts[c.which][i]=(c.rgb?0xff000000:0)|raw(c.address+i*(c.rgb?3:4),c.rgb?3:4);gpu[c.which?0x24:0x1c]&=~32;gpu[4]|=16;}
        catch(error){gpu[4]|=8;}clutJob=null;gpuFlags();}
      while(job&&job.next<=time+1e-15){if(++budget>100000)throw new Error('DMA2D event budget exceeded');const j=job,mode=(gpu[0]>>>16)&3;
        try{const of=gpu[0x34]&7,ff=gpu[0x1c]&15,bf=gpu[0x24]&15;
          if(mode===0||mode===3){const size=sizes[of],a=j.fg+j.x*size,b=j.out+j.x*size;
            // OCOLR already uses the selected output format. HAL converts an
            // ARGB8888 argument before writing this register in R2M mode.
            for(let k=0;k<size;k++)writeByte(b+k,mode===3?gpu[0x38]>>>(8*k):readByte(a+k));}
          else{const value=color(j.fg,j.x,ff,true),c=mode===2?blend(value,color(j.bg,j.x,bf,false)):value;output(j.out+j.x*sizes[of],c,of);}
          if(++j.x===j.width){j.x=0;j.y++;if(j.y===(gpu[0x48]&65535))gpu[4]|=4;
            if(j.y===j.height){job=null;gpu[0]&=~1;gpu[4]|=2;}
            else{j.fg+=Math.ceil((j.width+(gpu[0x10]&0x3fff))*sizes[mode===0?of:ff]);j.bg+=Math.ceil((j.width+(gpu[0x18]&0x3fff))*sizes[bf]);j.out+=(j.width+(gpu[0x40]&0x3fff))*sizes[of];}}
          j.next+=((gpu[0x4c]&1)?1+((gpu[0x4c]>>>8)&255):1)/env.frequency('ahb');
        }catch(error){job=null;gpu[0]&=~1;gpu[4]|=1;}gpuFlags();
      }
    }
    function cameraFlags(){camera[0x10]=camera[8]&camera[12];if(camera[0x10])env.irq(94);if(cameraFIFO.length)env.dma('DCMI','rx');}
    function cameraWord(value){if(cameraFIFO.length>=4)camera[8]|=2;else cameraFIFO.push(value>>>0);cameraFlags();}
    function cameraFrame(){if(pixelBits){cameraWord(pixelWord);pixelBits=pixelWord=0;}camera[8]|=1;if(camera[0]&2)camera[0]&=~1;cameraFlags();}
    function sampleCamera(){if(!env.enabled('ahb2',0)||!(camera[0]&0x4000))return;
      const cr=camera[0],pclk=!!env.read('DCMI','pclk'),hs=!!env.read('DCMI','hsync')!==!!(cr&64),vs=!!env.read('DCMI','vsync')!==!!(cr&128);
      camera[4]=(+hs)|(+vs<<1)|(cameraFIFO.length?4:0);
      if(vs!==lastVS){camera[8]|=8;if(!vs){x=y=0;}else if(cr&1)cameraFrame();}
      if(lastHS&&!hs){camera[8]|=16;y++;x=0;}
      if(pclk!==lastPixel&&pclk!==!!(cr&32)&&(cr&1)){
        const width=[8,10,12,14][(cr>>>10)&3];let value=0;for(let i=0;i<width;i++)if(env.read('DCMI','d'+i))value|=1<<i;
        let valid=hs&&!vs;
        if(cr&16){embedded.push(value&255);if(embedded.length>4)embedded.shift();valid=embeddedLine&&embeddedFrame;
          if(embedded.length===4&&embedded[0]===255&&embedded[1]===0&&embedded[2]===0){const code=embedded[3],escr=camera[24],esur=camera[28];
            for(let n=0;n<4;n++)if((code&((esur>>>(8*n))&255))===((escr>>>(8*n))&((esur>>>(8*n))&255))){
              if(n===0){embeddedFrame=true;x=y=0;}if(n===1)embeddedLine=true;if(n===2){embeddedLine=false;y++;x=0;}if(n===3){embeddedFrame=false;cameraFrame();}}
            valid=false;}
        }
        if(valid){const px=x++,crop=!(cr&4)||(px>=(camera[32]&0x3fff)&&px<=(camera[32]&0x3fff)+(camera[36]&0x3fff)&&y>=(camera[32]>>>16)&&y<=(camera[32]>>>16)+(camera[36]>>>16));
          if(crop){pixelWord|=value<<pixelBits;pixelBits+=width===8?8:16;if(pixelBits===32){cameraWord(pixelWord);pixelBits=pixelWord=0;}}}
      }
      lastPixel=pclk;lastHS=hs;lastVS=vs;cameraFlags();
    }
    class SAI {
      constructor(n){this.name='SAI1'+(n?'B':'A');this.base=0x40015804+n*32;this.bus='apb2';this.gate=22;this.reset();}
      reset(){this.r={0:0,4:0,8:7,12:0,16:0,20:0,24:0,28:0};this.fifo=[];this.next=Infinity;this.position=0;this.clock=false;this.shift=0;this.receive=0;this.lastClock=false;this.lastFS=false;}
      on(){return env.enabled('apb2',22)&&!!(this.r[0]&0x10000);}
      master(){return !(this.r[0]&2);}
      input(){return !!(this.r[0]&1);}
      bits(){return [0,0,8,10,16,20,24,32][(this.r[0]>>>5)&7];}
      frame(){return (this.r[8]&255)+1;}
      slot(){return [this.bits(),16,32,this.bits()][(this.r[12]>>>6)&3];}
      half(){const kernel=env.audioFrequency?.('sai')??48000000,div=(this.r[0]>>>20)&15;
        return (this.r[0]&0x80000)?1/(2*kernel):256*(div||1)/(kernel*this.frame());}
      status(){const threshold=[0,2,4,6,8][Math.min(4,this.r[4]&7)],request=this.input()?this.fifo.length>=Math.max(1,threshold):this.fifo.length<=threshold;
        return ((this.r[20]&~8)|(request?8:0)|(Math.min(4,Math.ceil(this.fifo.length/2))<<16))>>>0;}
      flags(){if(!this.on())return;const status=this.status();if(status&this.r[16]&127)env.irq(103);
        if((this.r[0]&0x20000)&&(status&8))env.dma(this.name,this.input()?'rx':'tx');}
      activeSlot(position){const slot=Math.floor(position/this.slot());return slot<=((this.r[12]>>>8)&15)&&!!(this.r[12]&(1<<(16+slot)));}
      bit(){const offset=this.position%this.slot(),first=this.r[12]&31;if(offset===first){this.receive=0;
          if(!this.input()&&this.activeSlot(this.position)){if(this.fifo.length)this.shift=this.fifo.shift();else{this.shift=0;this.r[20]|=1;}}}
        if(!this.input()){const index=offset-first,valid=index>=0&&index<this.bits()&&this.activeSlot(this.position);
          env.drive(this.name,'sd',valid?((this.shift>>>((this.r[0]&256)?index:this.bits()-1-index))&1)?2:1:1,env.now());}this.flags();}
      capture(){const offset=this.position%this.slot(),first=this.r[12]&31,index=offset-first;
        if(this.input()&&index>=0&&index<this.bits()&&this.activeSlot(this.position)){
          if(env.read(this.name,'sd'))this.receive|=1<<((this.r[0]&256)?index:this.bits()-1-index);
          if(index===this.bits()-1){if(this.fifo.length===8)this.r[20]|=1;else this.fifo.push(this.receive>>>0);}}
        this.position=(this.position+1)%this.frame();this.flags();}
      refresh(){if(!this.on()){this.next=Infinity;for(const role of ['sck','fs','sd','mclk'])env.drive(this.name,role,0,env.now());return;}
        if(this.input())env.drive(this.name,'sd',0,env.now());
        if(!this.master()){this.next=Infinity;env.drive(this.name,'sck',0,env.now());env.drive(this.name,'fs',0,env.now());}
        if(!this.bits()||this.slot()<this.bits()){this.r[20]|=32;this.flags();this.next=Infinity;return;}
        if(this.master()&&this.next===Infinity){this.position=0;this.clock=!!(this.r[0]&512);this.bit();this.next=env.now()+this.half();}this.flags();}
      advance(time){if(!this.on()||!this.master())return;let guard=0;while(this.next<=time+1e-15){if(++guard>100000)throw new Error('SAI event budget exceeded');const when=this.next;this.clock=!this.clock;
          env.drive(this.name,'sck',this.clock?2:1,when);
          const sample=this.clock!==!!(this.r[0]&512);
          if(sample)this.capture();else this.bit();
          const fsPosition=(this.position+((this.r[8]&0x40000)?1:0))%this.frame(),asserted=fsPosition<=((this.r[8]>>>8)&127),fs=asserted===!!(this.r[8]&0x20000);
          if(!sample)env.drive(this.name,'fs',fs?2:1,when);this.next=when+this.half();}}
      sample(){if(!this.on()||this.master())return;const clock=!!env.read(this.name,'sck'),fs=!!env.read(this.name,'fs');
        if(fs!==this.lastFS&&fs===!!(this.r[8]&0x20000))this.position=(this.r[8]&0x40000)?this.frame()-1:0;
        if(clock!==this.lastClock){if(clock!==!!(this.r[0]&512))this.capture();else this.bit();}this.lastClock=clock;this.lastFS=fs;}
      read(o){if(o===20)return this.status();if(o===28){const v=this.fifo.shift()??0;this.flags();return v;}return this.r[o]??0;}
      write(o,v,m){if(o===24)this.r[20]&=~(v&m&127);else if(o===28){if(this.fifo.length<8)this.fifo.push(v>>>0);else this.r[20]|=1;}
        else if(o!==20){this.r[o]=merge(this.r[o]??0,v,m);if(o===4&&(v&8)){this.fifo=[];this.r[4]&=~8;}}
        this.refresh();}
    }
    const units=[new SAI(0),new SAI(1)];
    return {units,inputSensitive:()=>!!(camera[0]&0x4001)||units.some(u=>u.on()),resumeClocks(delta){if(job)job.next+=delta;if(clutJob)clutJob.next+=delta;},read(address){if(address>=0x4002b000&&address<0x4002bc00){if(!env.enabled('ahb',23))return {value:0};const o=address-0x4002b000;return {value:o>=0x400?cluts[o>=0x800?1:0][(o&1023)>>>2]:gpu[o]??0};}
        if(address>=0x50050000&&address<=0x50050028){if(!env.enabled('ahb2',0))return {value:0};const o=address-0x50050000;
          if(o===40){const value=cameraFIFO.shift()??0;cameraFlags();return {value};}return {value:camera[o]??0};}
        const u=units.find(u=>address>=u.base&&address<u.base+32);return u?{value:env.enabled('apb2',22)?u.read(address-u.base):0}:null;},
      write(address,value,mask){if(address>=0x4002b000&&address<0x4002bc00){if(!env.enabled('ahb',23))return true;const o=address-0x4002b000;
          if(o>=0x400)cluts[o>=0x800?1:0][(o&1023)>>>2]=value>>>0;
          else if(o===8)gpu[4]&=~(value&mask&63);
          else if(o!==4){const previous=gpu[o]??0;gpu[o]=merge(previous,value,mask);
            if(o===0){if(value&4){job=null;gpu[0]&=~5;}else if((value&1)&&!(previous&1))startGPU();}
            if((o===0x1c||o===0x24)&&(value&32)){const which=+(o===0x24);clutJob={which,count:((value>>>8)&255)+1,rgb:!!(value&16),address:gpu[which?0x30:0x2c],next:env.now()+1e-6};}}
          gpuFlags();return true;}
        if(address>=0x50050000&&address<=0x50050028){if(!env.enabled('ahb2',0))return true;const o=address-0x50050000;
          if(o===20)camera[8]&=~(value&mask&31);else if(![4,8,16,40].includes(o))camera[o]=merge(camera[o]??0,value,mask);cameraFlags();return true;}
        const u=units.find(u=>address>=u.base&&address<u.base+32);if(!u)return false;if(env.enabled('apb2',22))u.write(address-u.base,value,mask);return true;},
      sample(){sampleCamera();units.forEach(u=>u.sample());},advance(time){advanceGPU(time);units.forEach(u=>u.advance(time));},
      flags(){gpuFlags();cameraFlags();units.forEach(u=>u.flags());},refresh:()=>units.forEach(u=>u.refresh()),
      next:()=>Math.min(job&&!(gpu[0]&2)?job.next:Infinity,clutJob?.next??Infinity,...units.map(u=>u.next)),
      reset(bus,mask){if(bus==='ahb'&&(mask&(1<<23)))resetGPU();if(bus==='ahb2'&&(mask&1))resetCamera();if(bus==='apb2'&&(mask&(1<<22)))units.forEach(u=>u.reset());},
      presentation:()=>({dma2d:{active:!!job},dcmi:{capturing:!!(camera[0]&1),queued:cameraFIFO.length},sai:units.map(u=>({name:u.name,enabled:u.on(),fifo:u.fifo.length}))})};
  };
})(globalThis);
