/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "gdb_remote.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace CIRCUITALIVE
{
namespace
{
using JSON=nlohmann::json;
constexpr char HEX[]="0123456789abcdef";
int Digit(char c){if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;if(c>='A'&&c<='F')return c-'A'+10;throw std::runtime_error("Invalid hex digit");}
std::uint32_t Number(std::string_view text)
{
    if(text.empty()||text.size()>8)throw std::runtime_error("Invalid RSP number");
    std::uint32_t number=0;for(char c:text)number=(number<<4)|Digit(c);return number;
}
std::vector<std::uint8_t> Decode(std::string_view text)
{
    if(text.size()%2||text.size()>16384)throw std::runtime_error("Invalid RSP hex data");
    std::vector<std::uint8_t> bytes;bytes.reserve(text.size()/2);
    for(std::size_t i=0;i<text.size();i+=2)bytes.push_back((Digit(text[i])<<4)|Digit(text[i+1]));
    return bytes;
}
std::string Encode(const std::vector<std::uint8_t>& bytes)
{std::string text;for(auto b:bytes){text+=HEX[b>>4];text+=HEX[b&15];}return text;}
JSON Call(const GDB_REMOTE::COMMAND& command,JSON request)
{
    auto result=JSON::parse(command(request.dump()));
    if(result.contains("error"))throw std::runtime_error(result.at("error").get<std::string>());
    return result;
}
std::string RegisterBytes(const JSON& values)
{
    std::vector<std::uint8_t> data;
    for(const auto& item:values){const auto value=item.get<std::uint32_t>();for(unsigned i=0;i<4;++i)data.push_back((value>>(8*i))&255);}
    return Encode(data);
}
std::pair<std::size_t,std::size_t> RegisterRange(unsigned reg,bool fpu)
{
    if(reg<23)return {reg*8,8};
    if(fpu&&reg<39)return {23*8+(reg-23)*16,16};
    if(fpu&&reg==39)return {55*8,8};
    throw std::runtime_error("Invalid ARM register number");
}
std::string HexNumber(unsigned value)
{std::string result;do{result+=HEX[value&15];value>>=4;}while(value);std::reverse(result.begin(),result.end());return result;}
}

GDB_REMOTE::GDB_REMOTE(COMMAND command):m_command(std::move(command))
{
    const auto info=Call(m_command,{{"operation","attach"}});m_fpu=info.at("fpu");
    m_target="<?xml version=\"1.0\"?><!DOCTYPE target SYSTEM \"gdb-target.dtd\"><target><architecture>arm</architecture><feature name=\"org.gnu.gdb.arm.m-profile\">";
    for(unsigned i=0;i<16;++i)
    {
        const auto name=i==13?"sp":i==14?"lr":i==15?"pc":"r"+std::to_string(i);
        const auto type=i==13?"data_ptr":i==15?"code_ptr":"uint32";
        m_target+="<reg name=\""+name+"\" bitsize=\"32\" regnum=\""+std::to_string(i)+"\" type=\""+type+"\"/>";
    }
    m_target+="<reg name=\"xpsr\" bitsize=\"32\" regnum=\"16\"/></feature><feature name=\"org.gnu.gdb.arm.m-system\"><reg name=\"msp\" bitsize=\"32\" regnum=\"17\"/><reg name=\"psp\" bitsize=\"32\" regnum=\"18\"/></feature><feature name=\"org.circuitalive.arm.special\">";
    unsigned reg=19;for(const auto* name:{"primask","basepri","faultmask","control"})
        m_target+="<reg name=\""+std::string(name)+"\" bitsize=\"32\" regnum=\""+std::to_string(reg++)+"\"/>";
    m_target+="</feature>";
    if(m_fpu)
    {
        m_target+="<feature name=\"org.gnu.gdb.arm.vfp\">";
        for(unsigned i=0;i<16;++i)m_target+="<reg name=\"d"+std::to_string(i)+"\" bitsize=\"64\" regnum=\""+std::to_string(23+i)+"\" type=\"ieee_double\"/>";
        m_target+="<reg name=\"fpscr\" bitsize=\"32\" regnum=\"39\"/></feature>";
    }
    m_target+="</target>";
    m_memory="<?xml version=\"1.0\"?><!DOCTYPE memory-map SYSTEM \"gdb-memory-map.dtd\"><memory-map>";
    m_memory+="<memory type=\"flash\" start=\"0x8000000\" length=\"0x"+HexNumber(info.at("flashBytes"))+"\"><property name=\"blocksize\">0x"+std::string(m_fpu?"4000":"400")+"</property></memory>";
    m_memory+="<memory type=\"ram\" start=\"0x20000000\" length=\"0x"+HexNumber(info.at("ramBytes"))+"\"/>";
    if(info.at("ccmBytes").get<unsigned>())m_memory+="<memory type=\"ram\" start=\"0x10000000\" length=\"0x"+HexNumber(info.at("ccmBytes"))+"\"/>";
    m_memory+="</memory-map>";
}

void GDB_REMOTE::Reply(const std::string& payload)
{
    std::string encoded;unsigned checksum=0;
    for(unsigned char c:payload)
    {
        if(c=='$'||c=='#'||c=='}'||c=='*'){encoded+='}';checksum+='}';c^=0x20;}
        encoded+=char(c);checksum+=c;
    }
    m_last="$"+encoded+"#"+HEX[(checksum>>4)&15]+HEX[checksum&15];
    if(m_output.size()+m_last.size()>65530)throw std::runtime_error("GDB response queue full");
    m_output+=m_last;
}
std::string GDB_REMOTE::StopReply()
{
    const auto info=Call(m_command,{{"operation","status"}});m_halted=info.at("halted");
    const auto reason=info.value("reason","");
    return std::string(reason=="interrupt"?"T02":"T05")+"thread:1;"+(reason=="breakpoint"?"hwbreak:;":"");
}

void GDB_REMOTE::Handle(const std::string& packet)
{
    const std::string_view p=packet;
    if(p.starts_with("qSupported")){Reply("PacketSize=4000;qXfer:features:read+;qXfer:memory-map:read+;QStartNoAckMode+;vContSupported+;hwbreak+");return;}
    if(p=="QStartNoAckMode"){Reply("OK");m_noAck=true;return;}
    if(p=="?"){Reply(StopReply());return;}
    if(p=="qAttached"){Reply("1");return;}
    if(p=="qC"){Reply("QC1");return;}
    if(p=="qfThreadInfo"){Reply("m1");return;}
    if(p=="qsThreadInfo"){Reply("l");return;}
    if(p=="qSymbol::"||p=="!"||p=="T1"){Reply("OK");return;}
    if(p.starts_with("H")){Reply(p=="Hg0"||p=="Hg1"||p=="Hc0"||p=="Hc1"||p=="Hc-1"?"OK":"E01");return;}
    if(p.starts_with("qXfer:"))
    {
        const std::string_view features="qXfer:features:read:target.xml:",memory="qXfer:memory-map:read::";
        const auto* data=p.starts_with(features)?&m_target:p.starts_with(memory)?&m_memory:nullptr;
        if(!data){Reply("");return;}
        const auto rest=p.substr(p.starts_with(features)?features.size():memory.size());const auto comma=rest.find(',');
        if(comma==rest.npos)throw std::runtime_error("Invalid qXfer request");
        const auto offset=Number(rest.substr(0,comma)),count=std::min(4096u,Number(rest.substr(comma+1)));
        if(offset>=data->size()){Reply("l");return;}
        Reply(std::string(offset+count>=data->size()?"l":"m")+data->substr(offset,count));return;
    }
    if(p=="g"||p.starts_with("p")||p.starts_with("G")||p.starts_with("P"))
    {
        const auto state=Call(m_command,{{"operation","registers"}});auto encoded=RegisterBytes(state.at("registers"));
        if(p=="g"){Reply(encoded);return;}
        if(p.front()=='p'){const auto [offset,size]=RegisterRange(Number(p.substr(1)),m_fpu);Reply(encoded.substr(offset,size));return;}
        if(p.front()=='G')
        {if(p.size()!=encoded.size()+1)throw std::runtime_error("Invalid register packet");encoded=p.substr(1);}
        else
        {
            const auto equal=p.find('=');if(equal==p.npos)throw std::runtime_error("Invalid register write");
            const auto reg=Number(p.substr(1,equal-1));const auto [offset,size]=RegisterRange(reg,m_fpu);
            if(p.size()-equal-1!=size)throw std::runtime_error("Invalid register size");
            encoded.replace(offset,size,p.substr(equal+1));
            // A write to MSP/PSP also changes the active r13 (and vice versa).
            if(reg==17||reg==18)
            {
                const auto& values=state.at("registers");
                const bool process=!(values[16].get<unsigned>()&511)&&(values[22].get<unsigned>()&2);
                if((reg==18)==process)encoded.replace(13*8,8,p.substr(equal+1));
            }
        }
        const auto bytes=Decode(encoded);JSON values=JSON::array();
        for(std::size_t i=0;i<bytes.size();i+=4){std::uint32_t value=0;for(unsigned k=0;k<4;++k)value|=std::uint32_t(bytes[i+k])<<(k*8);values.push_back(value);}
        Call(m_command,{{"operation","writeRegisters"},{"registers",values}});Reply("OK");return;
    }
    if(p.starts_with("m")||p.starts_with("M")||p.starts_with("X"))
    {
        const auto comma=p.find(','),colon=p.find(':');
        if(comma==p.npos)throw std::runtime_error("Invalid memory request");
        const auto address=Number(p.substr(1,comma-1)),size=Number(p.substr(comma+1,(colon==p.npos?p.size():colon)-comma-1));
        if(size>8192)throw std::runtime_error("Memory request too large");
        if(p.front()=='m'){const auto result=Call(m_command,{{"operation","readMemory"},{"address",address},{"size",size}});Reply(Encode(result.at("data").get<std::vector<std::uint8_t>>()));return;}
        if(colon==p.npos)throw std::runtime_error("Missing memory data");
        const auto data=p.front()=='M'?Decode(p.substr(colon+1)):std::vector<std::uint8_t>(p.begin()+colon+1,p.end());
        if(data.size()!=size)throw std::runtime_error("Invalid memory write size");
        Call(m_command,{{"operation","writeMemory"},{"address",address},{"data",data}});Reply("OK");return;
    }
    if(p.starts_with("Z")||p.starts_with("z"))
    {
        if(p.size()<3||(p[1]!='0'&&p[1]!='1')||p[2]!=','){Reply("");return;}
        const auto comma=p.find(',',3);if(comma==p.npos)throw std::runtime_error("Invalid breakpoint packet");
        const auto kind=Number(p.substr(comma+1));if(kind!=2&&kind!=3&&kind!=4)throw std::runtime_error("Invalid Thumb breakpoint kind");
        Call(m_command,{{"operation","breakpoint"},{"address",Number(p.substr(3,comma-3))},{"insert",p[0]=='Z'}});Reply("OK");return;
    }
    if(p=="vCont?"){Reply("vCont;c;s;t");return;}
    if(p=="vCont;t"||p=="vCont;t:1")
    {Call(m_command,{{"operation","halt"}});m_running=false;Reply(StopReply());return;}
    if(p.starts_with("c")||p.starts_with("s")||p=="vCont;c"||p=="vCont;s"||p=="vCont;c:1"||p=="vCont;s:1")
    {
        const bool step=p.front()=='s'||p.starts_with("vCont;s");
        if((p.front()=='c'||p.front()=='s')&&p.size()>1)
        {
            auto regs=Call(m_command,{{"operation","registers"}}).at("registers");regs[15]=Number(p.substr(1));
            Call(m_command,{{"operation","writeRegisters"},{"registers",regs}});
        }
        Call(m_command,{{"operation",step?"step":"continue"}});m_halted=false;m_running=true;return;
    }
    if(p.starts_with("vFlashErase:"))
    {
        const auto rest=p.substr(12);const auto comma=rest.find(',');if(comma==rest.npos)throw std::runtime_error("Invalid Flash erase");
        Call(m_command,{{"operation","flashErase"},{"address",Number(rest.substr(0,comma))},{"size",Number(rest.substr(comma+1))}});Reply("OK");return;
    }
    if(p.starts_with("vFlashWrite:"))
    {
        const auto colon=p.find(':',12);if(colon==p.npos)throw std::runtime_error("Invalid Flash write");
        Call(m_command,{{"operation","flashWrite"},{"address",Number(p.substr(12,colon-12))},
            {"data",std::vector<std::uint8_t>(p.begin()+colon+1,p.end())}});Reply("OK");return;
    }
    if(p=="vFlashDone"){Call(m_command,{{"operation","flashDone"}});Reply("OK");return;}
    if(p.starts_with("qRcmd,"))
    {
        const auto data=Decode(p.substr(6));const std::string command(data.begin(),data.end());
        if(command=="reset"||command=="reset halt"||command=="reset init"||command=="halt")
        {Call(m_command,{{"operation",command=="halt"?"halt":"reset"}});m_halted=true;m_running=false;Reply("OK");return;}
        if(command=="reset run"||command=="resume")
        {if(command=="reset run")Call(m_command,{{"operation","reset"}});Call(m_command,{{"operation","continue"}});m_halted=false;m_running=false;Reply("OK");return;}
        Reply("E01");return;
    }
    if(p=="D"||p.starts_with("D;"))
    {Call(m_command,{{"operation","detach"}});m_halted=false;m_running=false;m_detached=true;Reply("OK");return;}
    if(p=="k"||p.starts_with("vKill;"))
    {Call(m_command,{{"operation","disconnect"}});m_halted=true;m_running=false;if(p.front()=='v')Reply("OK");return;}
    // Unsupported optional packets must produce an empty reply, never OK.
    Reply("");
}

std::vector<std::uint8_t> GDB_REMOTE::Input(const std::vector<std::uint8_t>& input)
{
    m_output.clear();
    for(unsigned char c:input)
    {
        if(!m_phase)
        {
            if(c==3){Call(m_command,{{"operation","halt"}});m_running=false;Reply(StopReply());}
            else if(c=='-'&&!m_noAck)m_output+=m_last;
            else if(c=='$'){m_phase=1;m_checksum=0;m_wireSize=0;m_escaped=false;m_packet.clear();}
            continue;
        }
        if(m_phase==1)
        {
            if(c=='$'&&!m_escaped){m_checksum=0;m_wireSize=0;m_packet.clear();continue;}
            if(c=='#'&&!m_escaped){m_phase=2;continue;}
            if(++m_wireSize>16384){m_phase=0;if(!m_noAck)m_output+='-';continue;}
            m_checksum=(m_checksum+c)&255;
            if(m_escaped){m_packet+=char(c^0x20);m_escaped=false;}
            else if(c=='}')m_escaped=true;else m_packet+=char(c);
            continue;
        }
        try
        {
            if(m_phase==2){m_received=Digit(char(c))<<4;m_phase=3;continue;}
            m_received|=Digit(char(c));m_phase=0;
            if(m_received!=m_checksum){if(!m_noAck)m_output+='-';continue;}
            if(!m_noAck)m_output+='+';
            try{Handle(m_packet);}catch(const std::exception&){Reply("E01");}
        }
        catch(const std::exception&){m_phase=0;if(!m_noAck)m_output+='-';}
        if(m_output.size()>60000)break; // Bound pipelined or hostile input too.
    }
    return {m_output.begin(),m_output.end()};
}
std::vector<std::uint8_t> GDB_REMOTE::Poll()
{
    m_output.clear();const auto info=Call(m_command,{{"operation","status"}});m_halted=info.at("halted");
    if(m_running&&m_halted){m_running=false;Reply(StopReply());}
    return {m_output.begin(),m_output.end()};
}
}
