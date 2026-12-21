/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "host_at_modem.h"

#include <algorithm>
#include <charconv>
#include <stdexcept>

namespace CIRCUITALIVE
{
namespace
{
std::optional<unsigned> Number( const std::string& value )
{
    unsigned number=0;const auto result=std::from_chars(value.data(),value.data()+value.size(),number);
    if(result.ec!=std::errc{}||result.ptr!=value.data()+value.size())return {};
    return number;
}
std::vector<std::string> Arguments( const std::string& text )
{
    std::vector<std::string> args;std::string value;bool quoted=false,escaped=false;
    for(char c:text){
        if(escaped){value+=c;escaped=false;}
        else if(c=='\\'&&quoted)escaped=true;
        else if(c=='"')quoted=!quoted;
        else if(c==','&&!quoted){args.push_back(value);value.clear();}
        else value+=c;
    }
    if(quoted||escaped)return {};
    args.push_back(value);return args;
}
}

HOST_AT_MODEM::HOST_AT_MODEM(HOST_CONNECTION_CONFIG config,std::string ssid,
        std::string password,std::string virtualIp):m_config(std::move(config)),
        m_ssid(std::move(ssid)),m_password(std::move(password)),m_virtualIp(std::move(virtualIp))
{
    if(m_config.transport!="tcp-client"&&m_config.transport!="tcp-server"&&m_config.transport!="udp")
        throw std::runtime_error("AT module requires TCP or UDP transport");
    if(m_config.autoOpen)throw std::runtime_error("AT module requires on-demand host connections");
    if(m_ssid.size()>32||m_password.size()>64||m_virtualIp.size()>64)
        throw std::runtime_error("Invalid virtual Wi-Fi configuration");
    auto ip=m_config;ip.transport="udp";ip.address=m_virtualIp;ip.port=1;HOST_BRIDGE::Validate(ip);
}
void HOST_AT_MODEM::Output(const std::string& text)
{
    if(text.size()>m_config.queueBytes-m_output.size())throw std::runtime_error("AT response queue overflow");
    m_output.insert(m_output.end(),text.begin(),text.end());
}
void HOST_AT_MODEM::Reset(HOST_BRIDGE& bridge)
{
    bridge.SetEnabled(m_config.id,false);m_command.clear();m_output.clear();m_payload.clear();m_remaining=0;
    m_echo=true;m_joined=m_open=m_connecting=m_sending=m_discard=false;Output("\r\nready\r\n");
}
void HOST_AT_MODEM::Input(std::uint8_t byte,HOST_BRIDGE& bridge,double time)
{
    if(m_remaining){
        m_payload.push_back(byte);
        if(!--m_remaining){
            if(bridge.Send(m_config.id,std::move(m_payload)))m_sending=true;
            else Output("\r\nSEND FAIL\r\n");
            m_payload.clear();
        }
        return;
    }
    if(byte=='\r')return;
    if(byte=='\n'){
        if(m_discard){m_discard=false;m_command.clear();Output("\r\nERROR\r\n");return;}
        auto command=std::move(m_command);m_command.clear();if(command.empty())return;
        if(m_echo)Output(command+"\r\n");
        Command(command,bridge,time);return;
    }
    if(m_discard)return;
    if(byte<32||byte==127||m_command.size()>=1024){m_discard=true;return;}
    m_command+=char(byte);
}
void HOST_AT_MODEM::Command(const std::string& command,HOST_BRIDGE& bridge,double time)
{
    if(command=="AT+RST"){Reset(bridge);return;}
    if(m_sending||m_connecting){Output("\r\nbusy p...\r\n");return;}
    const auto ok=[&]{Output("\r\nOK\r\n");};const auto error=[&]{Output("\r\nERROR\r\n");};
    if(command=="AT"){ok();return;}
    if(command=="ATE0"||command=="ATE1"){m_echo=command=="ATE1";ok();return;}
    if(command=="AT+GMR"){Output("\r\nCircuitAlive virtual AT network adapter (protocol abstraction)\r\n");ok();return;}
    if(command=="AT+CWMODE=1"||command=="AT+CIPMUX=0"||command=="AT+CIPMODE=0"){ok();return;}
    if(command=="AT+CWMODE?"){Output("\r\n+CWMODE:1\r\n");ok();return;}
    if(command.starts_with("AT+CWJAP=")){
        const auto args=Arguments(command.substr(9));
        if(args.size()!=2||args[0]!=m_ssid||args[1]!=m_password){error();return;}
        m_joined=true;Output("\r\nWIFI CONNECTED\r\nWIFI GOT IP\r\n");ok();return;
    }
    if(command=="AT+CWQAP"||command=="AT+CIPCLOSE"||command=="AT+CIPSERVER=0"){
        bridge.SetEnabled(m_config.id,false);m_open=false;
        if(command=="AT+CWQAP"){m_joined=false;Output("\r\nWIFI DISCONNECT\r\n");}
        else Output("\r\nCLOSED\r\n");
        ok();return;
    }
    if(command=="AT+CIFSR"){
        if(!m_joined){error();return;}
        Output("\r\n+CIFSR:STAIP,\""+m_virtualIp+"\"\r\n");ok();return;
    }
    if(command.starts_with("AT+CIPSTART=")){
        const auto args=Arguments(command.substr(12));
        const auto port=args.size()==3?Number(args[2]):std::nullopt;
        const auto protocol=m_config.transport=="udp"?"UDP":"TCP";
        if(!m_joined||m_open||args.size()!=3||!port||*port!=m_config.port
           ||args[0]!=protocol||args[1]!=m_config.address||m_config.transport=="tcp-server"){
            bridge.ReportError(m_config.id,"AT connection is outside the approved endpoint");error();return;
        }
        bridge.SetEnabled(m_config.id,true);m_connecting=true;m_deadline=time+10;return;
    }
    if(command.starts_with("AT+CIPSERVER=1,")){
        const auto port=Number(command.substr(15));
        if(!m_joined||!port||*port!=m_config.port||m_config.transport!="tcp-server"){
            bridge.ReportError(m_config.id,"AT connection is outside the approved endpoint");error();return;
        }
        bridge.SetEnabled(m_config.id,true);m_open=true;ok();return;
    }
    if(command.starts_with("AT+CIPSEND=")){
        const auto size=Number(command.substr(11));
        const auto states=bridge.Status();const auto state=std::find_if(states.begin(),states.end(),[&](const auto& s){return s.id==m_config.id;});
        if(!m_open||!size||!*size||*size>std::min<std::size_t>(65535,m_config.queueBytes)
           ||state==states.end()||state->state!="connected"){error();return;}
        m_remaining=*size;m_payload.clear();m_payload.reserve(*size);Output("\r\nOK\r\n>");return;
    }
    error(); // Unsupported commands never trigger OS work.
}
void HOST_AT_MODEM::Poll(HOST_BRIDGE& bridge,double time)
{
    const auto states=bridge.Status();const auto state=std::find_if(states.begin(),states.end(),[&](const auto& s){return s.id==m_config.id;});
    if(state==states.end())return;
    const bool failed=state->state=="retrying"||state->state=="disconnected"||state->state=="unavailable";
    if(m_connecting){
        if(state->state=="connected"||state->queuedRx){m_connecting=false;m_open=true;Output("\r\nCONNECT\r\n\r\nOK\r\n");}
        else if(failed||time>=m_deadline){bridge.SetEnabled(m_config.id,false);m_connecting=false;Output("\r\nERROR\r\n");}
    }
    if(m_sending){
        if(failed){m_sending=false;Output("\r\nSEND FAIL\r\n");}
        else if(state->state=="connected"&&!state->queuedTx){m_sending=false;Output("\r\nSEND OK\r\n");}
    }
    if(m_open&&failed&&!state->queuedRx){m_open=false;bridge.SetEnabled(m_config.id,false);Output("\r\nCLOSED\r\n");}
    if(!m_open||!m_joined||(state->state!="connected"&&!failed)||m_output.size()+64>=m_config.queueBytes)return;
    std::vector<std::uint8_t> bytes;
    if(m_config.transport=="udp"){
        const auto packet=bridge.ReceivePacket(m_config.id);if(!packet)return;bytes=*packet;
        if(bytes.size()+32>m_config.queueBytes-m_output.size()){
            bridge.ReportError(m_config.id,"AT receive packet exceeds queue capacity",bytes.size());return;
        }
    }else bytes=bridge.Receive(m_config.id,std::min<std::size_t>(2048,m_config.queueBytes-m_output.size()-32));
    if(bytes.empty())return;
    Output("\r\n+IPD,"+std::to_string(bytes.size())+":");m_output.insert(m_output.end(),bytes.begin(),bytes.end());
}
std::vector<std::uint8_t> HOST_AT_MODEM::Read(std::size_t maximum)
{
    const auto size=std::min(maximum,m_output.size());std::vector<std::uint8_t> bytes;
    bytes.insert(bytes.end(),m_output.begin(),m_output.begin()+size);m_output.erase(m_output.begin(),m_output.begin()+size);return bytes;
}
}
