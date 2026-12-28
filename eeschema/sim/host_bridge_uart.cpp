/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "host_bridge_uart.h"
#include "host_bridge_access.h"
#include "host_usb_transfer.h"
#include "host_bridge_arduino.h"
#include "host_bridge_gdb.h"
#include "arduino_firmware.h"
#include "programmable_pipeline.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <set>
#include <string_view>

namespace CIRCUITALIVE
{
void HOST_INTERFACE_RUNTIME::Configure(const std::vector<PROGRAMMABLE_DEVICE_CONFIG>& devices,const std::vector<std::string>& signals,const std::vector<std::string>& grants)
{
    m_bridge.Stop();m_uarts.clear();m_usb.clear();m_network.clear();m_arduinos.clear();m_esps.clear();m_debuggers.clear();m_inactive.clear();m_enabled=m_activated=false;
    const auto connections=HostConnectionRequests(devices);
    for(const auto& config:connections)if(config.transport=="gdb")
    {DEBUGGER debugger;debugger.id=config.id;debugger.target=nlohmann::json::parse(config.contextJson).at("target");m_debuggers.push_back(std::move(debugger));}
    for(const auto& device:devices){
        if(!UsesHostBridge(device))continue;
        if(!HostConnectionEnabled(device,devices))
        {
            const auto options=nlohmann::json::parse(device.optionsJson);
            const bool cable=options.value("hostConnected",1.)==1;
            m_inactive[device.id]=nlohmann::json{{"kind","host"},{"state",cable?"unattached":"disconnected"},
                {"endpoint",""},{"transport",options.value("transport","")},{"error",""},
                {"detail",cable?"No compatible controller is wired to this component":"Host cable disconnected"}}.dump();
            continue;
        }
        const auto config=*std::find_if(connections.begin(),connections.end(),[&](const auto& c){return c.id==device.id;});
        const auto options=nlohmann::json::parse(device.optionsJson);
        if(device.device=="host_ethernet"||device.device=="host_wifi"){
            NETWORK network;network.id=device.id;network.phyAddress=options.value("phyAddress",0u);
            if(network.phyAddress>31)throw std::runtime_error("Invalid Ethernet PHY address");
            const auto attachment=HostControllerAttachment(device,devices);
            network.firmware=attachment.controller;network.pins=attachment.pins;
            auto net=[](const auto& d,const std::string& pin){const auto it=std::find_if(d.bindings.begin(),d.bindings.end(),[&](const auto& b){return b.id==pin;});return it==d.bindings.end()?std::string{}:it->signal;};
            auto input=[&](const char* pin){const auto signal=net(device,pin);const auto it=std::find(signals.begin(),signals.end(),signal);
                if(!signal.empty()&&it==signals.end())throw std::runtime_error("Missing Host Ethernet supply signal");return std::size_t(it-signals.begin());};
            network.vcc=input("VCC");network.gnd=input("GND");
            network.physical=options.value("attachment","")=="ethernet-rmii";
            network.attached=options.contains("attachment");
            network.wifi=device.device=="host_wifi";
            network.minimum=options.value("supplyMin",2.);network.maximum=options.value("supplyMax",3.6);
            if(network.physical){network.reset=input("RESET");network.analog1=input("VDDA1");network.analog2=input("VDDA2");network.strap=input("PHYAD0");}
            m_network.push_back(std::move(network));continue;
        }
        if(device.device=="host_usb"){
            USB usb;usb.id=device.id;
            usb.firmware=HostControllerAttachment(device,devices).controller;
            usb.physical=options.value("attachment","")=="usb-device";
            if(usb.physical)
            {
                auto input=[&](const char* pin){const auto b=std::find_if(device.bindings.begin(),device.bindings.end(),[&](const auto& p){return p.id==pin;});
                    if(b==device.bindings.end())throw std::runtime_error("Missing USB connector supply input");
                    const auto it=std::find(signals.begin(),signals.end(),b->signal);
                    if(!b->signal.empty()&&it==signals.end())throw std::runtime_error("Missing USB supply signal");
                    return std::size_t(it-signals.begin());};
                usb.vcc=input("VCC");usb.gnd=input("GND");
            }
            m_usb.push_back(std::move(usb));continue;
        }
        if(device.device!="host_uart")continue;
        if(config.transport=="arduino")
        {
            ARDUINO board;board.id=device.id;board.target=options.at("programmerTarget");
            board.profile=options.at("arduinoBoard");board.firmwarePath=options.value("uploadFirmwarePath","");m_arduinos.push_back(std::move(board));
        }
        if(config.transport=="esp")
        {
            ESP_BOARD board;board.id=device.id;board.target=options.at("programmerTarget");
            board.chip=options.at("espChip");board.capacity=options.at("flashBytes");
            board.firmwarePath=options.value("uploadFirmwarePath","");m_esps.push_back(std::move(board));
        }
        UART uart{};uart.config=config;uart.minimum=options.value("supplyMin",1.8);uart.maximum=options.value("supplyMax",5.5);
        if(!std::isfinite(uart.minimum)||!std::isfinite(uart.maximum)||uart.minimum<=0||uart.maximum<uart.minimum)throw std::runtime_error("Invalid Host UART supply range");
        uart.powerMinimum=options.value("powerMin",uart.minimum);uart.powerMaximum=options.value("powerMax",uart.maximum);
        if(!std::isfinite(uart.powerMinimum)||!std::isfinite(uart.powerMaximum)||uart.powerMinimum<=0||uart.powerMaximum<uart.powerMinimum)
            throw std::runtime_error("Invalid Host UART supply range");
        uart.framing=options.value("framing","stream");
        if(uart.framing!="stream"&&uart.framing!="line"&&uart.framing!="slip")throw std::runtime_error("Unknown Host UART packet framing");
        if((config.transport=="tap"||config.transport=="tun")&&uart.framing!="slip")throw std::runtime_error("TAP/TUN requires SLIP packet framing");
        std::size_t index=0;for(const auto* name:{"VCC","GND","RX","CTS","POWER","ENABLE","RESET"}){
            const auto binding=std::find_if(device.bindings.begin(),device.bindings.end(),[&](const auto& p){return p.id==name;});
            if(binding==device.bindings.end()){
                if(index<3||(index==3&&config.flow=="rtscts"))throw std::runtime_error("Missing Host UART input: "+std::string(name));
                uart.inputs[index++]=signals.size();continue;
            }
            if(index==4)uart.hasPower=true;
            if(index==5)uart.hasEnable=true;
            if(index==6)uart.hasReset=true;
            const auto signal=std::find(signals.begin(),signals.end(),binding->signal);
            if(!binding->signal.empty()&&signal==signals.end())throw std::runtime_error("Missing Host UART electrical signal");
            uart.inputs[index++]=binding->signal.empty()?signals.size():signal-signals.begin();
        }
        for(const auto* name:{"TX","RTS"}){
            const bool found=std::any_of(device.bindings.begin(),device.bindings.end(),[&](const auto& p){return p.id==name&&p.driverSlot>=0;});
            if(!found&&(std::string(name)=="TX"||config.flow=="rtscts"))throw std::runtime_error("Missing Host UART output driver");
            if(std::string(name)=="RTS")uart.hasRts=found;
        }
        const auto protocol=options.value("protocol","transparent");
        if(protocol=="esp-at"){
            if(uart.framing!="stream")throw std::runtime_error("AT module requires stream UART framing");
            uart.modem=std::make_unique<HOST_AT_MODEM>(config,options.value("ssid","CircuitAlive"),
                options.value("password",""),options.value("virtualIp","192.0.2.2"));
        }else if(protocol!="transparent")throw std::runtime_error("Unknown Host UART protocol");
        m_uarts.push_back(std::move(uart));
    }
    m_bridge.Configure(connections,grants);m_enabled=!connections.empty();Reset();
}
void HOST_INTERFACE_RUNTIME::Reset()
{
    m_poll=m_enabled?0:NEVER;m_usbPoll=m_networkPoll=m_programmingPoll=0;
    for(auto& debugger:m_debuggers){debugger.remote.reset();debugger.generation=0;debugger.replies.clear();debugger.halted=true;debugger.pc=0;}
    for(auto& board:m_arduinos){board.programmer.reset();board.replies.clear();board.generation=0;}
    for(auto& board:m_esps){board.programmer.reset();board.replies.clear();board.previousFlash.clear();board.generation=0;}
    for(auto& n:m_network){n.outgoing.clear();n.powered=false;}
    for(auto& usb:m_usb){usb.responses.clear();usb.powered=false;}
    for(auto& uart:m_uarts){uart.txNext=uart.rxNext=NEVER;uart.txDrive=uart.rtsDrive=-1;uart.previous=true;
        if(uart.modem)uart.modem->Reset(m_bridge);
        uart.receiving=uart.powered=false;uart.frame.clear();uart.incoming.clear();uart.packet.clear();uart.escaped=uart.discard=false;}
}
bool HOST_INTERFACE_RUNTIME::ExchangeDebug(PROGRAMMABLE_PIPELINE& runtime)
{
    if(m_debuggers.empty()||!m_activated||runtime.HasPrefetch())return false;
    bool halted=false;
    for(auto& debugger:m_debuggers)
    {
        if(!runtime.ProgrammingReady(debugger.target))continue;
        auto command=[&runtime,target=debugger.target](const std::string& request){return runtime.DebugCommand(target,request);};
        auto send=[&](std::vector<std::uint8_t> bytes)
        {
            if(bytes.empty())return;
            if(debugger.replies.size()>=16)throw std::runtime_error("GDB reply queue overflow");
            debugger.replies.push_back(GdbPacket(GDB_EVENT::DATA,debugger.generation,bytes));
        };
        // Backpressure applies before consuming a command, so a slow debugger
        // cannot grow runtime reply buffers without bound.
        for(unsigned count=0;count<16&&debugger.replies.size()<8;++count)
        {
            const auto packet=m_bridge.ReceivePacket(debugger.id);if(!packet)break;
            if(packet->size()<5)throw std::runtime_error("Invalid GDB bridge event");
            std::uint32_t generation=0;for(unsigned i=0;i<4;++i)generation|=std::uint32_t((*packet)[i+1])<<(8*i);
            const auto type=static_cast<GDB_EVENT>((*packet)[0]);
            if(type==GDB_EVENT::CONNECT)
            {
                debugger.replies.clear();debugger.generation=generation;
                debugger.remote=std::make_unique<GDB_REMOTE>(command);
            }
            else if(generation==debugger.generation&&type==GDB_EVENT::DISCONNECT)
            {
                // A clean detach resumes; an interrupted connection holds the
                // target. A subsequent client starts with fresh protocol state.
                if(debugger.remote&&!debugger.remote->Detached())command(R"({"operation":"disconnect"})");
                debugger.remote.reset();debugger.replies.clear();debugger.generation=0;
            }
            else if(generation==debugger.generation&&type==GDB_EVENT::DATA&&debugger.remote)
                send(debugger.remote->Input({packet->begin()+5,packet->end()}));
        }
        if(debugger.remote)send(debugger.remote->Poll());
        const auto state=nlohmann::json::parse(command(R"({"operation":"status"})"));
        debugger.halted=state.value("halted",true);debugger.pc=state.value("pc",0u);
        halted|=debugger.halted;
        while(!debugger.replies.empty()&&m_bridge.TransmitReady(debugger.id,debugger.replies.front().size()))
        {
            if(!m_bridge.Send(debugger.id,debugger.replies.front()))break;
            debugger.replies.pop_front();
        }
    }
    return halted;
}
void HOST_INTERFACE_RUNTIME::ExchangeUSB(PROGRAMMABLE_PIPELINE& runtime,double time)
{
    if(m_usb.empty()||!m_activated||time+1e-12<m_usbPoll)return;
    m_usbPoll=time+1e-5;
    for(auto& usb:m_usb){
        if(usb.firmware.empty()||(usb.physical&&!usb.powered))continue;
        std::vector<HOST_USB_TRANSFER> requests;
        for(unsigned count=0;count<16;++count){auto packet=m_bridge.ReceivePacket(usb.id);if(!packet)break;requests.push_back(DecodeHostUSB(*packet));}
        for(const auto& response:runtime.ExchangeUSB(usb.firmware,requests)){
            if(usb.responses.size()>=128)throw std::runtime_error("USB completion queue overflow");
            usb.responses.push_back(EncodeHostUSB(response));
        }
        while(!usb.responses.empty()&&m_bridge.TransmitReady(usb.id,usb.responses.front().size())){
            if(!m_bridge.Send(usb.id,usb.responses.front()))throw std::runtime_error("USB completion exceeds Host Bridge queue capacity");
            usb.responses.pop_front();
        }
    }
}
void HOST_INTERFACE_RUNTIME::ExchangeNetwork(PROGRAMMABLE_PIPELINE& runtime,double time)
{
    if(m_network.empty()||!m_activated||time+1e-12<m_networkPoll)return;
    m_networkPoll=time+100e-6;const auto states=m_bridge.Status();
    for(auto& network:m_network){
        if(network.firmware.empty())continue;
        const auto state=std::find_if(states.begin(),states.end(),[&](const auto& s){return s.id==network.id;});
        const HOST_NETWORK_LINK link{network.powered&&state!=states.end()&&state->state=="connected",network.phyAddress,network.pins};
        std::vector<HOST_NETWORK_FRAME> frames;
        for(unsigned count=0;count<8;count++){
            auto packet=m_bridge.ReceivePacket(network.id);if(!packet)break;
            if(packet->size()<14||packet->size()>1518){m_bridge.ReportError(network.id,"Ethernet frame exceeds supported size",packet->size());continue;}
            if(link.connected){HOST_NETWORK_FRAME frame;frame.bytes=std::move(*packet);frames.push_back(std::move(frame));}
        }
        for(auto& frame:runtime.ExchangeNetwork(network.firmware,frames,link)){
            if(network.outgoing.size()>=32){m_bridge.ReportError(network.id,"Ethernet transmit queue overflow",frame.bytes.size());continue;}
            if(link.connected)network.outgoing.push_back(std::move(frame.bytes));
        }
        if(!link.connected){network.outgoing.clear();continue;}
        while(!network.outgoing.empty()&&m_bridge.TransmitReady(network.id,network.outgoing.front().size())){
            if(!m_bridge.Send(network.id,network.outgoing.front()))break;
            network.outgoing.pop_front();
        }
    }
}
void HOST_INTERFACE_RUNTIME::ExchangeProgramming(PROGRAMMABLE_PIPELINE& runtime,double time)
{
    if((m_arduinos.empty()&&m_esps.empty())||!m_activated||runtime.HasPrefetch()||time+1e-12<m_programmingPoll)return;
    m_programmingPoll=time+.001;
    for(auto& board:m_arduinos)
    {
        if(!runtime.ProgrammingReady(board.target))continue;
        if(!board.programmer)board.programmer=std::make_unique<ARDUINO_PROGRAMMER>(
            [&runtime,target=board.target,path=board.firmwarePath](const auto& operation,const auto& image)
            {
                // This callback runs only at a confirmed frontier in the solver
                // process, after the exact connection/save path was authorized.
                if(operation=="commit")SaveArduinoFirmware(std::filesystem::u8path(path),image);
                return runtime.ProgramFirmware(target,operation,image);
            },board.profile);
        const auto found=std::find_if(m_uarts.begin(),m_uarts.end(),[&](const auto& u){return u.config.id==board.id;});
        auto& uart=*found;
        for(unsigned count=0;count<16;++count)
        {
            const auto packet=m_bridge.ReceivePacket(board.id);if(!packet)break;
            if(packet->size()<5)throw std::runtime_error("Invalid Arduino input packet");
            std::uint32_t generation=0;for(unsigned i=0;i<4;i++)generation|=std::uint32_t((*packet)[i+1])<<(i*8);
            const auto type=static_cast<ARDUINO_PACKET>((*packet)[0]);
            std::vector<std::uint8_t> bytes(packet->begin()+5,packet->end());
            if(type==ARDUINO_PACKET::CONNECT)
            {
                board.programmer->Disconnect();board.generation=generation;board.replies.clear();
                uart.incoming.clear();uart.frame.clear();uart.receiving=false;uart.rxNext=uart.txNext=NEVER;
            }
            else if(type==ARDUINO_PACKET::DISCONNECT&&generation==board.generation)
            {board.programmer->Disconnect();board.generation=0;board.replies.clear();}
            else if(type==ARDUINO_PACKET::PROGRAM&&generation==board.generation&&generation)
            {
                try
                {
                    if(!uart.powered)throw std::runtime_error("Power the simulated Arduino board before uploading firmware");
                    auto reply=board.programmer->Input(bytes);
                    if(!reply.empty())
                    {
                        if(board.replies.size()>=128)throw std::runtime_error("Arduino programmer reply queue overflow");
                        board.replies.push_back(ArduinoPacket(ARDUINO_PACKET::PROGRAM,generation,reply));
                    }
                }
                catch(const std::exception& error)
                {board.programmer->Disconnect();m_bridge.ReportError(board.id,error.what());}
            }
            else if(type==ARDUINO_PACKET::SERIAL)
            {
                if(!board.programmer->Programming()&&bytes.size()<=uart.config.queueBytes-uart.incoming.size())
                    uart.incoming.insert(uart.incoming.end(),bytes.begin(),bytes.end());
                else m_bridge.ReportError(board.id,"Serial input discarded during upload or receive queue overflow",bytes.size());
            }
            else if(type==ARDUINO_PACKET::BAUD&&bytes.size()==4)
            {
                unsigned baud=0;for(unsigned i=0;i<4;i++)baud|=unsigned(bytes[i])<<(i*8);
                if(baud&&baud<=1000000)uart.config.baud=baud;
            }
        }
        while(!board.replies.empty()&&m_bridge.TransmitReady(board.id,board.replies.front().size()))
        {if(!m_bridge.Send(board.id,board.replies.front()))break;board.replies.pop_front();}
    }
    for(auto& board:m_esps)
    {
        if(!runtime.ProgrammingReady(board.target))continue;
        if(!board.programmer)board.programmer=std::make_unique<ESP_PROGRAMMER>(board.chip,board.capacity,
            [&runtime,&board](const auto& operation,const auto& image){
                const auto path=std::filesystem::u8path(board.firmwarePath);
                if(operation=="begin")
                {
                    auto result=runtime.ProgramFirmware(board.target,operation,image);
                    board.previousFile=!path.empty()&&std::filesystem::exists(path);
                    board.previousFlash=result;return result;
                }
                if(operation=="commit")
                {
                    SaveArduinoFirmware(path,image);
                    try{auto result=runtime.ProgramFirmware(board.target,operation,image);board.previousFlash.clear();return result;}
                    catch(...)
                    {
                        if(!path.empty())
                        {if(board.previousFile)SaveArduinoFirmware(path,board.previousFlash);else std::filesystem::remove(path);}
                        throw;
                    }
                }
                auto result=runtime.ProgramFirmware(board.target,operation,image);board.previousFlash.clear();return result;
            });
        const auto found=std::find_if(m_uarts.begin(),m_uarts.end(),[&](const auto& u){return u.config.id==board.id;});
        auto& uart=*found;
        for(unsigned count=0;count<32;++count)
        {
            const auto packet=m_bridge.ReceivePacket(board.id);if(!packet)break;
            if(packet->size()<5)throw std::runtime_error("Invalid ESP serial input packet");
            std::uint32_t generation=0;for(unsigned i=0;i<4;++i)generation|=std::uint32_t((*packet)[i+1])<<(i*8);
            const auto type=static_cast<ARDUINO_PACKET>((*packet)[0]);
            std::vector<std::uint8_t> bytes(packet->begin()+5,packet->end());
            if(type==ARDUINO_PACKET::CONNECT)
            {
                board.programmer->Disconnect();board.generation=generation;board.replies.clear();
                uart.incoming.clear();uart.frame.clear();uart.receiving=false;uart.rxNext=uart.txNext=NEVER;
            }
            else if(generation!=board.generation||!generation)continue;
            else if(type==ARDUINO_PACKET::DISCONNECT)
            {board.programmer->Disconnect();board.generation=0;board.replies.clear();}
            else if(type==ARDUINO_PACKET::RESET)
            {if(uart.powered)board.programmer->Reset();}
            else if(type==ARDUINO_PACKET::BAUD&&bytes.size()==4)
            {
                unsigned baud=0;for(unsigned i=0;i<4;++i)baud|=unsigned(bytes[i])<<(i*8);
                if(baud&&baud<=4000000)uart.config.baud=baud;
            }
            else if(type==ARDUINO_PACKET::PROGRAM)
            {
                try
                {
                    if(!uart.powered)throw std::runtime_error("Power the simulated ESP before uploading");
                    auto reply=board.programmer->Input(bytes);
                    if(!reply.empty())
                    {
                        if(board.replies.size()>=128)throw std::runtime_error("ESP programmer reply queue overflow");
                        board.replies.push_back(ArduinoPacket(ARDUINO_PACKET::PROGRAM,generation,reply));
                    }
                    auto serial=board.programmer->TakeSerial();
                    if(serial.size()>uart.config.queueBytes-uart.incoming.size())throw std::runtime_error("ESP serial input queue overflow");
                    uart.incoming.insert(uart.incoming.end(),serial.begin(),serial.end());
                }
                catch(const std::exception& error)
                {board.programmer->Disconnect();m_bridge.ReportError(board.id,error.what());}
            }
        }
        while(!board.replies.empty()&&m_bridge.TransmitReady(board.id,board.replies.front().size()))
        {if(!m_bridge.Send(board.id,board.replies.front()))break;board.replies.pop_front();}
    }
}
double HOST_INTERFACE_RUNTIME::Deadline() const
{
    double next=m_poll;for(const auto& uart:m_uarts)next=std::min({next,uart.rxNext,uart.txNext});return next;
}
std::vector<PROGRAMMABLE_PIN_STATE> HOST_INTERFACE_RUNTIME::Observe(double time,const std::vector<double>& values)
{
    std::vector<PROGRAMMABLE_PIN_STATE> events;if(!m_enabled)return events;
    if(!m_activated){m_bridge.Activate();m_activated=true;}
    m_bridge.Synchronize(time);
    auto read=[&](std::size_t input){return input<values.size()?values[input]:0.;};
    for(auto& usb:m_usb)if(usb.physical)
    {
        const double supply=read(usb.vcc)-read(usb.gnd);
        const bool powered=supply>=usb.minimum&&supply<=usb.maximum;
        if(powered!=usb.powered){m_bridge.SetEnabled(usb.id,powered);if(!powered)usb.responses.clear();}
        usb.powered=powered;
    }
    for(auto& n:m_network)
    {
        const double ground=read(n.gnd),supply=read(n.vcc)-ground;
        bool powered=supply>=n.minimum&&supply<=n.maximum;
        if(n.physical)
        {
            powered=powered&&read(n.reset)-ground>supply*.5
                &&read(n.analog1)-ground>=3&&read(n.analog1)-ground<=3.6
                &&read(n.analog2)-ground>=3&&read(n.analog2)-ground<=3.6;
            if(powered&&!n.powered)n.phyAddress=read(n.strap)-ground>supply*.5?1:0;
        }
        if(n.attached&&powered!=n.powered)m_bridge.SetEnabled(n.id,powered);
        n.powered=powered;
    }
    for(auto& u:m_uarts){
        auto read=[&](unsigned index){return u.inputs[index]<values.size()?values[u.inputs[index]]:0.;};
        const auto ground=read(1),supply=read(0)-ground,power=read(4)-ground;
        const bool powered=supply>=u.minimum&&supply<=u.maximum
            &&(!u.hasPower||(power>=u.powerMinimum&&power<=u.powerMaximum))
            &&(!u.hasEnable||read(5)-ground>supply*.5)&&(!u.hasReset||read(6)-ground>supply*.5);
        const bool line=read(2)-ground>supply*.5,cts=read(3)-ground<supply*.5;
        const auto active=[&](const auto& board){return board.id==u.config.id&&board.programmer&&board.programmer->Programming();};
        const bool programming=std::any_of(m_arduinos.begin(),m_arduinos.end(),active)
            ||std::any_of(m_esps.begin(),m_esps.end(),active);
        const double period=1./u.config.baud;
        auto drive=[&](const char* pin,int value,int& previous){if(std::string_view(pin)=="RTS"&&!u.hasRts)return;if(value!=previous){previous=value;events.push_back({u.config.id,pin,static_cast<PROGRAMMABLE_DRIVE>(value),time});}};
        if(!powered){if(u.powered&&u.modem)u.modem->Reset(m_bridge);u.frame.clear();u.incoming.clear();u.packet.clear();u.escaped=u.discard=false;u.receiving=false;u.txNext=u.rxNext=NEVER;drive("TX",0,u.txDrive);drive("RTS",0,u.rtsDrive);u.previous=line;u.powered=false;continue;}
        if(!u.powered){u.previous=line;u.powered=true;u.txNext=time+period;if(u.modem)u.modem->Reset(m_bridge);}
        if(programming){u.previous=line;u.receiving=false;u.rxNext=NEVER;}
        if(!programming&&!u.receiving&&u.previous&&!line){u.receiving=true;u.rxIndex=u.rxValue=u.rxParity=0;u.rxNext=time+period*.5;}
        if(u.receiving&&time+1e-12>=u.rxNext){
            if(!u.rxIndex){if(line){u.receiving=false;u.rxNext=NEVER;}else{u.rxIndex=1;u.rxNext+=period;}}
            else if(u.rxIndex<=u.config.dataBits){if(line)u.rxValue|=1u<<(u.rxIndex-1);u.rxParity^=unsigned(line);++u.rxIndex;u.rxNext+=period;}
            else if(u.config.parity!="none"&&u.rxIndex==u.config.dataBits+1){
                if(unsigned(line)!=(u.rxParity^(u.config.parity=="odd"?1u:0u)))u.rxValue|=256;
                ++u.rxIndex;u.rxNext+=period;
            }else{
                if(!line)u.rxValue|=256;
                const auto firstStop=u.config.dataBits+1+(u.config.parity!="none"?1:0);
                if(u.config.stopBits>1&&u.rxIndex==firstStop){
                    // Sample the centre of the additional stop interval: 1.25
                    // bits from its start for 1.5 stops, or 1.5 for two stops.
                    ++u.rxIndex;u.rxNext+=period*(u.config.stopBits==1.5?.75:1);
                }else{if(u.rxValue&256)m_bridge.FramingError(u.config.id);else{
                    auto byte=std::uint8_t(u.rxValue);
                    if(u.modem)u.modem->Input(byte,m_bridge,time);
                    else if(u.framing=="stream")m_bridge.Send(u.config.id,(u.config.transport=="arduino"||u.config.transport=="esp")
                        ?ArduinoPacket(ARDUINO_PACKET::SERIAL,0,{byte}):std::vector<std::uint8_t>{byte});
                    else if((u.framing=="slip"&&byte==0xc0)||(u.framing=="line"&&byte==10)){
                        if(u.escaped){u.discard=true;m_bridge.ReportError(u.config.id,"Invalid SLIP escape",u.packet.size()+1);}
                        if(u.framing=="line"&&!u.discard)u.packet.push_back(byte);
                        if(!u.discard&&!u.packet.empty())m_bridge.Send(u.config.id,std::move(u.packet));
                        u.packet.clear();u.escaped=u.discard=false;
                    }else if(!u.discard){
                        if(u.framing=="slip"&&!u.escaped&&byte==0xdb)u.escaped=true;
                        else{
                            if(u.escaped){if(byte==0xdc)byte=0xc0;else if(byte==0xdd)byte=0xdb;else{u.discard=true;m_bridge.ReportError(u.config.id,"Invalid SLIP escape",u.packet.size()+2);u.packet.clear();}u.escaped=false;}
                            if(u.packet.size()>=std::min<std::size_t>(65535,u.config.queueBytes)){u.discard=true;m_bridge.ReportError(u.config.id,"UART packet overflow",u.packet.size()+1);u.packet.clear();}
                            else if(!u.discard)u.packet.push_back(byte);
                        }
                    }
                }
                u.receiving=false;u.rxNext=NEVER;}}
        }
        u.previous=line;
        if(time+1e-12>=m_poll){
            if(u.modem){u.modem->Poll(m_bridge,time);const auto bytes=u.modem->Read(u.config.queueBytes-u.incoming.size());u.incoming.insert(u.incoming.end(),bytes.begin(),bytes.end());}
            else if(u.config.transport=="arduino"||u.config.transport=="esp"){} // Multiplexed at a confirmed firmware frontier.
            else if(u.framing=="slip"){
                if(u.incoming.empty()){
                    const auto packet=m_bridge.ReceivePacket(u.config.id);std::vector<std::uint8_t> bytes;
                    if(packet){bytes.push_back(0xc0);for(auto byte:*packet){if(byte==0xc0||byte==0xdb){bytes.push_back(0xdb);bytes.push_back(byte==0xc0?0xdc:0xdd);}else bytes.push_back(byte);}bytes.push_back(0xc0);}
                    if(bytes.size()<=u.config.queueBytes)u.incoming.insert(u.incoming.end(),bytes.begin(),bytes.end());
                    else m_bridge.ReportError(u.config.id,"SLIP receive packet exceeds queue capacity",packet?packet->size():0);
                }
            }else{const auto bytes=m_bridge.Receive(u.config.id,u.config.queueBytes-u.incoming.size());u.incoming.insert(u.incoming.end(),bytes.begin(),bytes.end());}
        }
        if(!u.frame.empty()&&time+1e-12>=u.txNext){
            if(++u.txIndex==u.frame.size()){u.frame.clear();u.txNext=NEVER;}
            else{drive("TX",u.frame[u.txIndex]?2:1,u.txDrive);u.txNext+=period*(u.txIndex+1==u.frame.size()?u.config.stopBits:1);}
        }
        // Establish an idle HIGH interval after power/reset before a first
        // start bit, so the MCU can observe its falling edge electrically.
        if(u.frame.empty()&&time+1e-12>=u.txNext)u.txNext=NEVER;
        if(u.frame.empty()&&u.txNext==NEVER&&!u.incoming.empty()&&(u.config.flow!="rtscts"||cts)){
            const auto byte=u.incoming.front();u.incoming.pop_front();u.frame={false};unsigned parity=0;
            for(unsigned bit=0;bit<u.config.dataBits;++bit){const bool value=(byte>>bit)&1;u.frame.push_back(value);parity^=unsigned(value);}
            if(u.config.parity!="none")u.frame.push_back(parity^(u.config.parity=="odd"?1u:0u));
            u.frame.push_back(true);
            u.txIndex=0;u.txNext=time+period;drive("TX",1,u.txDrive);
        }else if(u.frame.empty())drive("TX",2,u.txDrive);
        drive("RTS",u.config.flow=="rtscts"?(m_bridge.TransmitReady(u.config.id)?1:2):0,u.rtsDrive);
    }
    if(time+1e-12>=m_poll)m_poll=time+.001;
    return events;
}
std::map<std::string,std::string> HOST_INTERFACE_RUNTIME::Presentation() const
{
    auto out=m_inactive;
    for(const auto& s:m_bridge.Status()){
        auto info=nlohmann::json{{"kind","host"},{"transport",s.transport},{"state",s.state},{"endpoint",s.endpoint},
        {"error",s.error},{"tx",s.transmitted},{"rx",s.received},{"dropped",s.dropped},{"framing_errors",s.framingErrors},
        {"queued_tx",s.queuedTx},{"queued_rx",s.queuedRx},{"lag_seconds",s.lagSeconds},{"last_tx",s.lastTx},{"last_rx",s.lastRx}};
        for(const auto& uart:m_uarts)if(uart.config.id==s.id&&uart.modem){
            info["protocol"]="esp-at";info["ssid"]=uart.modem->Ssid();info["virtual_ip"]=uart.modem->VirtualIp();
            info["wifi_state"]=uart.modem->Joined()?"associated":"disconnected";
        }
        for(const auto& uart:m_uarts)if(uart.config.id==s.id){info["baud"]=uart.config.baud;info["powered"]=uart.powered;}
        for(const auto& usb:m_usb)if(usb.id==s.id){
            info["protocol"]="usbip";info["controller"]=usb.firmware;
            if(usb.physical)info["powered"]=usb.powered;
            if(usb.firmware.empty()){info["state"]="unavailable";info["error"]="Connect D+/D- directly to one compatible USB device controller";}
        }
        for(const auto& n:m_network)if(n.id==s.id){
            info["protocol"]=n.wifi?"esp-wifi":"ethernet-rmii";info["controller"]=n.firmware;if(!n.wifi)info["phy_address"]=n.phyAddress;
            info["link"]=n.powered&&s.state=="connected";
            if(n.firmware.empty()){info["state"]="unavailable";info["error"]="Connect all nine RMII/MDIO signals directly to one compatible Ethernet controller";}
        }
        for(const auto& board:m_arduinos)if(board.id==s.id)
        {
            info["protocol"]="arduino-stk500v1";info["controller"]=board.target;
            info["programming"]=board.programmer&&board.programmer->Programming();
            info["firmware_file"]=board.firmwarePath;
        }
        for(const auto& board:m_esps)if(board.id==s.id)
        {
            info["protocol"]="esp-rom-esptool";info["controller"]=board.target;
            info["programming"]=board.programmer&&board.programmer->Programming();
            info["firmware_file"]=board.firmwarePath;
        }
        for(const auto& debugger:m_debuggers)if(debugger.id==s.id)
        {info["protocol"]="gdb-rsp";info["controller"]=debugger.target;info["halted"]=debugger.halted;info["pc"]=debugger.pc;}
        out[s.id]=info.dump();
    }
    return out;
}
}
