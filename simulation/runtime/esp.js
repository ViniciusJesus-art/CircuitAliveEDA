/* CircuitAlive ESP8266 / classic ESP32 backend.
 * SPDX-License-Identifier: GPL-3.0-or-later
 * CPU/ROM state is private to one native worker per instance. The circuit owns
 * time and voltages; the worker has no external network transport.
 */
(function(global){
  'use strict';
  global.createDevice=function(config){
    if(config.device!=='esp8266'&&config.device!=='esp32')throw new Error('Unsupported ESP device');
    if(typeof global.__caEspCreate!=='function')throw new Error('ESP requires the CircuitAlive native worker');
    const pins=new Set(config.pins),options=config.options||{};
    // Development boards can tie EN internally instead of exposing a pad.
    for(const pin of ['VCC','GND'])if(!pins.has(pin))throw new Error('Missing ESP pin '+pin);
    const native=global.__caEspCreate(JSON.stringify({id:config.id,device:config.device,clockHz:config.clockHz,options}),config.firmware);
    const staticPins=new Set([...(options.staticInputs||[]),...(options.unconnectedPins||[]),...(options.constantInputs||[])]);
    const staticPads=Array.isArray(options.staticInputs)&&config.pins.every(p=>!/^GPIO\d+$|^ADC0$/.test(p)||staticPins.has(p));
    let now=0,nativeNow=0,epoch=0,diagnostic='',networkConnected=null,networkFrames=[];
    let programming=false,waiting=!!options.waitForUpload,previousFlash='',pending=[];
    function exchange(request){const result=native.exchange(JSON.stringify(request));if(result.error)throw new Error(result.error);return result;}
    function retainFrames(frames){
      if(networkFrames.length+frames.length>32)throw new Error('ESP pending network batch exceeds its bound');
      networkFrames.push(...frames);
    }
    function advanceTo(time,inputs,held=false){
      if(!Number.isFinite(time)||time<now)throw new Error('ESP time must be monotonic');
      if(time===now)return {time:now,events:[],needsInputs:true};
      // External edges can wake an idle CPU without an MMIO read. Only extend
      // the input sampling window when topology or the solver proves it held.
      const window=(held||staticPads) ? .001 : config.quantumSeconds;
      if(programming||waiting){const events=pending;pending=[];now=Math.min(time,now+window);return {time:now,events,needsInputs:true};}
      const limit=Math.min(time,now+window),shift=now-nativeNow;
      const result=exchange({op:'advance',time:nativeNow+(limit-now),inputs,inputsHeld:held||staticPads});
      // Keep native and circuit frontiers separately. Subtracting/adding a
      // restart epoch can round one ULP past the exact solver deadline.
      const reached=Math.min(limit,now+Math.max(0,result.time-nativeNow));
      nativeNow=result.time;
      for(const e of result.events){
        e.time+=shift;
        if(e.time<now&&now-e.time<=1e-12)e.time=now;
        if(e.time>reached&&e.time-reached<=1e-12)e.time=reached;
      }
      for(const f of result.network||[])f.at+=shift;
      result.time=reached;epoch=reached-nativeNow;
      if(result.network)retainFrames(result.network);
      if(result.diagnostic)diagnostic=result.diagnostic;
      const events=pending.concat(result.events.filter(e=>pins.has(e.pin)));pending=[];now=result.time;
      return {time:now,events,needsInputs:true};
    }
    function restart(flash){
      const nextOptions={...options};
      // SDK recognition is performed internally from the uploaded image. An
      // ELF/CAESP profile for an older image must never follow a new upload.
      delete nextOptions.networkSdk;delete nextOptions.networkSymbols;delete nextOptions.networkImageBytes;
      exchange({op:'restart',configuration:{op:'configure',id:config.id,device:config.device,
        clockHz:config.clockHz,options:nextOptions,firmware:flash}});
      epoch=now;nativeNow=0;programming=false;waiting=flash==='f'.repeat(flash.length);previousFlash='';
      networkFrames=[];networkConnected=null;diagnostic='';
      pending=config.pins.filter(p=>/^GPIO\d+$/.test(p)).map(pin=>({pin,drive:0,time:now}));
    }
    return {
      immutableInputSnapshots:true,
      boundedWindows:true,
      reset(){throw new Error('Reset ESP through its EN/RESET pin or reset the simulation');},
      advanceTo(time,inputs){return advanceTo(time,inputs).events;},
      prepareWindow(time,inputs){return advanceTo(time,inputs);},
      prepareHeldWindow(time,inputs){return advanceTo(time,inputs,true);},
      programFirmware(request){
        if(options.espIde!==1)throw new Error('ESP IDE connection is disabled');
        if(request.operation==='begin'){
          if(programming)throw new Error('ESP upload already active');
          previousFlash=exchange({op:'flash'}).flash;programming=true;
          pending=config.pins.filter(p=>/^GPIO\d+$/.test(p)).map(pin=>({pin,drive:0,time:now}));
          return previousFlash;
        }
        if(request.operation==='commit'){
          if(!programming)throw new Error('Start the ESP upload first');
          restart(request.imageHex);return '';
        }
        if(request.operation==='abort'){
          if(programming)restart(previousFlash);return '';
        }
        if(request.operation==='reset'){
          restart(programming?previousFlash:exchange({op:'flash'}).flash);return '';
        }
        throw new Error('Unsupported ESP programming operation');
      },
      nextEventTime(){return now+config.quantumSeconds;},
      networkExchange(frames,link){
        if(programming||waiting)return [];
        const connected=!!link.connected;
        if(!connected)networkFrames=[];
        if(frames.length||networkConnected!==connected){
          const result=exchange({op:'network',frames,connected});
          if(epoch)for(const f of result)f.at+=epoch;
          retainFrames(result);networkConnected=connected;
        }
        const result=networkFrames;networkFrames=[];return result;
      },
      debugCommand(request){return exchange({op:'debug',request});},
      presentation(){return diagnostic?{diagnostic}:{};}
    };
  };
})(globalThis);
