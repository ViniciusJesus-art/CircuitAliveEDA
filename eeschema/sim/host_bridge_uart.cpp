/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "host_bridge_uart.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace CIRCUITALIVE
{
void HOST_INTERFACE_RUNTIME::Configure(const std::vector<PROGRAMMABLE_DEVICE_CONFIG>& devices,const std::vector<std::string>& signals)
{
    m_bridge.Stop();m_uarts.clear();m_enabled=m_activated=false;std::vector<HOST_CONNECTION_CONFIG> connections;
    for(const auto& device:devices){
        if(device.engine!="native"||!device.device.starts_with("host_"))continue;
        if(device.device!="host_uart"&&device.device!="host_usb"&&device.device!="host_wifi")throw std::runtime_error("Unknown Host Interface device");
        const auto options=nlohmann::json::parse(device.optionsJson);HOST_CONNECTION_CONFIG config;
        auto integer=[&](const char* name,unsigned fallback){
            const double value=options.value(name,double(fallback));
            if(!std::isfinite(value)||value<0||value>4294967295.||std::floor(value)!=value)throw std::runtime_error("Host option must be an integer: "+std::string(name));
            return unsigned(value);
        };
        config.id=device.id;config.transport=options.value("transport",device.device=="host_usb"?"usb":device.device=="host_wifi"?"wifi":"pty");
        config.endpoint=options.value("endpoint","");config.address=options.value("address","127.0.0.1");
        config.port=integer("port",0);config.localPort=integer("localPort",0);
        config.baud=integer("baud",115200);config.dataBits=integer("dataBits",8);config.stopBits=options.value("stopBits",1.);
        config.parity=options.value("parity","none");config.flow=options.value("flow","none");
        const auto reconnect=integer("reconnect",1);if(reconnect>1)throw std::runtime_error("Host reconnect must be 0 or 1");config.reconnect=reconnect;
        config.queueBytes=integer("queueBytes",65536);HOST_BRIDGE::Validate(config);connections.push_back(config);
        if(device.device!="host_uart")continue;
        UART uart{};uart.config=config;uart.minimum=options.value("supplyMin",1.8);uart.maximum=options.value("supplyMax",5.5);
        if(!std::isfinite(uart.minimum)||!std::isfinite(uart.maximum)||uart.minimum<=0||uart.maximum<uart.minimum)throw std::runtime_error("Invalid Host UART supply range");
        uart.framing=options.value("framing","stream");
        if(uart.framing!="stream"&&uart.framing!="line"&&uart.framing!="slip")throw std::runtime_error("Unknown Host UART packet framing");
        if((config.transport=="tap"||config.transport=="tun")&&uart.framing!="slip")throw std::runtime_error("TAP/TUN requires SLIP packet framing");
        std::size_t index=0;for(const auto* name:{"VCC","GND","RX","CTS"}){
            const auto binding=std::find_if(device.bindings.begin(),device.bindings.end(),[&](const auto& p){return p.id==name;});
            if(binding==device.bindings.end())throw std::runtime_error("Missing Host UART input: "+std::string(name));
            const auto signal=std::find(signals.begin(),signals.end(),binding->signal);
            if(!binding->signal.empty()&&signal==signals.end())throw std::runtime_error("Missing Host UART electrical signal");
            uart.inputs[index++]=binding->signal.empty()?signals.size():signal-signals.begin();
        }
        for(const auto* name:{"TX","RTS"})if(std::none_of(device.bindings.begin(),device.bindings.end(),[&](const auto& p){return p.id==name&&p.driverSlot>=0;}))
            throw std::runtime_error("Missing Host UART output driver");
        m_uarts.push_back(std::move(uart));
    }
    m_bridge.Configure(connections);m_enabled=!connections.empty();Reset();
}
void HOST_INTERFACE_RUNTIME::Reset()
{
    m_poll=m_enabled?0:NEVER;
    for(auto& uart:m_uarts){uart.txNext=uart.rxNext=NEVER;uart.txDrive=uart.rtsDrive=-1;uart.previous=true;
        uart.receiving=uart.powered=false;uart.frame.clear();uart.incoming.clear();uart.packet.clear();uart.escaped=uart.discard=false;}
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
    for(auto& u:m_uarts){
        auto read=[&](unsigned index){return u.inputs[index]<values.size()?values[u.inputs[index]]:0.;};
        const auto ground=read(1),supply=read(0)-ground;const bool powered=supply>=u.minimum&&supply<=u.maximum;
        const bool line=read(2)-ground>supply*.5,cts=read(3)-ground<supply*.5;
        const double period=1./u.config.baud;
        auto drive=[&](const char* pin,int value,int& previous){if(value!=previous){previous=value;events.push_back({u.config.id,pin,static_cast<PROGRAMMABLE_DRIVE>(value),time});}};
        if(!powered){u.frame.clear();u.incoming.clear();u.packet.clear();u.escaped=u.discard=false;u.receiving=false;u.txNext=u.rxNext=NEVER;drive("TX",0,u.txDrive);drive("RTS",0,u.rtsDrive);u.previous=line;u.powered=false;continue;}
        if(!u.powered){u.previous=line;u.powered=true;}
        if(!u.receiving&&u.previous&&!line){u.receiving=true;u.rxIndex=u.rxValue=u.rxParity=0;u.rxNext=time+period*.5;}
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
                    if(u.framing=="stream")m_bridge.Send(u.config.id,{byte});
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
            if(u.framing=="slip"){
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
        if(u.frame.empty()&&!u.incoming.empty()&&(u.config.flow!="rtscts"||cts)){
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
    std::map<std::string,std::string> out;
    for(const auto& s:m_bridge.Status())out[s.id]=nlohmann::json{{"kind","host"},{"transport",s.transport},{"state",s.state},{"endpoint",s.endpoint},
        {"error",s.error},{"tx",s.transmitted},{"rx",s.received},{"dropped",s.dropped},{"framing_errors",s.framingErrors},
        {"queued_tx",s.queuedTx},{"queued_rx",s.queuedRx},{"lag_seconds",s.lagSeconds},{"last_tx",s.lastTx},{"last_rx",s.lastRx}}.dump();
    return out;
}
}
