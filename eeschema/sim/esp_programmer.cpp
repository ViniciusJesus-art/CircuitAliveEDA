/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "esp_programmer.h"
#include <boost/uuid/detail/md5.hpp>
#include <zlib.h>
#include <algorithm>
#include <array>
#include <stdexcept>

namespace CIRCUITALIVE
{
namespace
{
using BYTES=ESP_PROGRAMMER::BYTES;
std::uint32_t Word(const BYTES& b,std::size_t at)
{
    if(at>b.size()||b.size()-at<4)throw std::runtime_error("Truncated ESP loader word");
    return b[at]|(std::uint32_t(b[at+1])<<8)|(std::uint32_t(b[at+2])<<16)|(std::uint32_t(b[at+3])<<24);
}
void Append(BYTES& bytes,std::uint32_t value)
{for(unsigned i=0;i<4;++i)bytes.push_back(value>>(i*8));}
BYTES Slip(const BYTES& bytes)
{
    BYTES result{0xc0};
    for(auto b:bytes)
        if(b==0xc0){result.push_back(0xdb);result.push_back(0xdc);}
        else if(b==0xdb){result.push_back(0xdb);result.push_back(0xdd);}
        else result.push_back(b);
    result.push_back(0xc0);return result;
}
BYTES Md5(const std::uint8_t* data,std::size_t size)
{
    boost::uuids::detail::md5 hash;hash.process_bytes(data,size);
    boost::uuids::detail::md5::digest_type digest;hash.get_digest(digest);
    BYTES out;
    for(auto word:digest)
        if constexpr(sizeof(digest[0])==1)out.push_back(word);
        else for(int shift=24;shift>=0;shift-=8)out.push_back(word>>shift);
    return out;
}
}
ESP_PROGRAMMER::ESP_PROGRAMMER(std::string chip,std::size_t capacity,EXCHANGE exchange):
    m_chip(std::move(chip)),m_capacity(capacity),m_exchange(std::move(exchange))
{
    if((m_chip!="esp8266"&&m_chip!="esp32")||capacity<262144||capacity>16*1024*1024
        ||(capacity&(capacity-1)))throw std::runtime_error("Invalid ESP programmer profile");
}
void ESP_PROGRAMMER::Enter()
{
    if(m_active)return;
    m_flash=m_exchange("begin",{});
    if(m_flash.size()!=m_capacity)throw std::runtime_error("ESP flash capacity changed during programming");
    m_active=true;m_dirty=m_eraseOnly=false;m_stub=false;m_blocks=m_sequence=m_written=m_readSize=0;
    m_registers.clear();m_compressed.clear();
}
void ESP_PROGRAMMER::Commit()
{
    if(!m_active)return;
    if(m_sequence!=m_blocks)throw std::runtime_error("Incomplete ESP flash download");
    m_exchange(m_dirty?"commit":"abort",m_dirty?m_flash:BYTES{});
    m_flash.clear();m_active=m_dirty=false;
}
void ESP_PROGRAMMER::Disconnect()
{
    if(m_active){if(m_eraseOnly&&m_dirty)Commit();else m_exchange("abort",{});}
    m_active=m_stub=m_dirty=m_receiving=m_escaped=false;
    m_frame.clear();m_flash.clear();m_compressed.clear();m_serial.clear();m_readSize=0;
}
void ESP_PROGRAMMER::Reset()
{
    if(m_active){if(m_sequence==m_blocks)Commit();else Disconnect();}
    m_readSize=0;
    m_exchange("reset",{});
}
ESP_PROGRAMMER::BYTES ESP_PROGRAMMER::ReadNext()
{
    if(m_readSent==m_readSize)
    {
        auto result=Slip(Md5(m_flash.data()+m_readOffset,m_readSize));m_readSize=0;return result;
    }
    const auto count=std::min(m_readBlock,m_readSize-m_readSent);
    BYTES block(m_flash.begin()+m_readOffset+m_readSent,m_flash.begin()+m_readOffset+m_readSent+count);
    m_readSent+=count;return Slip(block);
}
ESP_PROGRAMMER::BYTES ESP_PROGRAMMER::TakeSerial()
{auto result=std::move(m_serial);m_serial.clear();return result;}
ESP_PROGRAMMER::BYTES ESP_PROGRAMMER::Reply(unsigned command,std::uint32_t value,BYTES data,unsigned error) const
{
    data.push_back(error?1:0);data.push_back(error);
    if(m_chip=="esp32"&&!m_stub){data.push_back(0);data.push_back(0);}
    BYTES packet{1,std::uint8_t(command),std::uint8_t(data.size()),std::uint8_t(data.size()>>8)};
    Append(packet,value);packet.insert(packet.end(),data.begin(),data.end());return Slip(packet);
}
std::uint32_t ESP_PROGRAMMER::ReadRegister(std::uint32_t address) const
{
    if(address==0x40001000)return m_chip=="esp32"?0x00f01d83:0xfff0c101;
    if(address==(m_chip=="esp32"?0x3ff40014u:0x60000014u))
        return (m_chip=="esp32"?40000000u:52000000u)/m_baud;
    if(m_chip=="esp32")
    {
        if(address==0x3ff5a004)return 0x12345678;
        if(address==0x3ff5a008)return 0x0000246f;
        if(address==0x3ff5a00c)return 1u<<15;
        if(address==0x3ff5a014)return 1u<<20;
        if(address==0x3ff6607c)return 1u<<31;
    }
    else
    {
        if(address==0x3ff00050)return 0x56000000;
        if(address==0x3ff00054)return 0x00001234;
        if(address==0x3ff0005c)return 0x0018fe34;
    }
    const auto found=m_registers.find(address);return found==m_registers.end()?0:found->second;
}
void ESP_PROGRAMMER::WriteRegister(std::uint32_t address,std::uint32_t value,std::uint32_t mask)
{
    if(m_registers.size()>=1024&&!m_registers.contains(address))throw std::runtime_error("ESP loader register bound exceeded");
    m_registers[address]=(ReadRegister(address)&~mask)|(value&mask);
    const std::uint32_t base=m_chip=="esp32"?0x3ff42000:0x60000200;
    if(address==base&&(value&(1u<<18)))
    {
        const auto command=ReadRegister(base+0x24)&255;
        const auto data=base+(m_chip=="esp32"?0x80:0x40);
        unsigned exponent=0;for(auto size=m_capacity;size>1;size>>=1)++exponent;
        m_registers[data]=command==0x9f?0x40ef|(exponent<<16):0;
        m_registers[address]=0;
    }
}
ESP_PROGRAMMER::BYTES ESP_PROGRAMMER::Command(const BYTES& packet)
{
    if(packet.size()<8||packet[0]!=0||std::size_t(packet[2]|(packet[3]<<8))!=packet.size()-8)
        return {};
    const unsigned command=packet[1];const BYTES data(packet.begin()+8,packet.end());
    auto word=[&](std::size_t n){return Word(data,n*4);};
    auto bounds=[&](std::size_t address,std::size_t count){
        if(address>m_capacity||count>m_capacity-address)throw std::runtime_error("ESP flash access exceeds selected capacity");};
    try
    {
        if(command==8)
        {
            if(data.size()!=36||data[0]!=7||data[1]!=7||data[2]!=0x12||data[3]!=0x20
                ||!std::all_of(data.begin()+4,data.end(),[](auto b){return b==0x55;}))return Reply(command,0,{},5);
            Enter();BYTES replies;
            for(unsigned i=0;i<8;++i){auto reply=Reply(command,0x20120707);replies.insert(replies.end(),reply.begin(),reply.end());}
            return replies;
        }
        if(!m_active)return {};
        switch(command)
        {
        case 0xa:return Reply(command,ReadRegister(word(0)));
        case 0x9:WriteRegister(word(0),word(1),word(2));return Reply(command);
        case 0x5: // RAM stub download is bounded and acknowledged as ROM services.
            if(word(0)>256*1024||word(2)>65519)return Reply(command,0,{},0xe);
            return Reply(command);
        case 0x7:
        case 0x3:
        case 0x11:
        {
            const auto size=word(0),sequence=word(1);
            if(data.size()!=16+size||size>65519)return Reply(command,0,{},5);
            unsigned checksum=0xef;for(auto i=data.begin()+16;i!=data.end();++i)checksum^=*i;
            if(checksum!=Word(packet,4))return Reply(command,0,{},m_stub?0xc1:7);
            if(command==7)return Reply(command);
            if(sequence!=m_sequence||m_sequence>=m_blocks||size>m_block)return Reply(command,0,{},5);
            if((command==0x11)!=m_deflate)return Reply(command,0,{},5);
            if(m_deflate)
            {
                if(m_compressed.size()+size>m_capacity+65536)return Reply(command,0,{},0xb);
                m_compressed.insert(m_compressed.end(),data.begin()+16,data.end());
                if(m_sequence+1==m_blocks)
                {
                    BYTES decoded(m_size);uLongf count=m_size;
                    if(uncompress(decoded.data(),&count,m_compressed.data(),m_compressed.size())!=Z_OK||count>m_size)
                        return Reply(command,0,{},0xb);
                    bounds(m_offset,count);std::copy_n(decoded.begin(),count,m_flash.begin()+m_offset);
                    m_written=count;m_compressed.clear();
                }
            }
            else
            {
                bounds(m_offset+m_written,size);
                std::copy(data.begin()+16,data.end(),m_flash.begin()+m_offset+m_written);m_written+=size;
            }
            ++m_sequence;m_dirty=true;return Reply(command);
        }
        case 0x6:
        {
            auto reply=Reply(command);
            if(!word(0)){m_stub=true;const auto hello=Slip({'O','H','A','I'});reply.insert(reply.end(),hello.begin(),hello.end());}
            return reply;
        }
        case 0x2:
        case 0x10:
        {
            if(m_sequence!=m_blocks)return Reply(command,0,{},5);
            m_size=word(0);m_blocks=word(1);m_block=word(2);m_offset=word(3);
            bounds(m_offset,m_size);
            if((m_blocks&&(!m_block||m_block>65519))||m_blocks>m_capacity)return Reply(command,0,{},5);
            m_deflate=command==0x10;m_sequence=m_written=0;m_compressed.clear();m_eraseOnly=false;
            if(m_size)
            {
                const auto end=std::min(m_capacity,(m_offset+m_size+4095)&~std::size_t(4095));
                std::fill(m_flash.begin()+(m_offset&~std::size_t(4095)),m_flash.begin()+end,255);m_dirty=true;
            }
            return Reply(command);
        }
        case 0x4:
        case 0x12:
        case 0xd3:
        {auto reply=Reply(command);Commit();return reply;}
        case 0xb:
            if(word(1)!=m_capacity)return Reply(command,0,{},1);
            return Reply(command);
        case 0xd:return Reply(command);
        case 0xf:
            if(word(0)<300||word(0)>4000000)return Reply(command,0,{},1);
            m_baud=word(0);return Reply(command);
        case 0x13:
        {
            const auto address=word(0),size=word(1);bounds(address,size);
            auto digest=Md5(m_flash.data()+address,size);
            if(!m_stub){BYTES hex;const char* digits="0123456789abcdef";for(auto b:digest){hex.push_back(digits[b>>4]);hex.push_back(digits[b&15]);}digest=std::move(hex);}
            return Reply(command,0,std::move(digest));
        }
        case 0xd0:
            if(!m_stub)return Reply(command,0,{},1);
            std::fill(m_flash.begin(),m_flash.end(),255);m_dirty=m_eraseOnly=true;return Reply(command);
        case 0xd1:
        {
            if(!m_stub)return Reply(command,0,{},1);
            const auto address=word(0),size=word(1);bounds(address,size);
            if((address|size)&4095)return Reply(command,0,{},1);
            std::fill_n(m_flash.begin()+address,size,255);m_dirty=m_eraseOnly=true;return Reply(command);
        }
        case 0xd2:
        {
            if(!m_stub)return Reply(command,0,{},1);
            const auto address=word(0),size=word(1),block=word(2);bounds(address,size);
            if(!size||!block||block>4096)return Reply(command,0,{},1);
            m_readOffset=address;m_readSize=size;m_readBlock=block;m_readSent=0;
            auto result=Reply(command);const auto next=ReadNext();result.insert(result.end(),next.begin(),next.end());return result;
        }
        default:return Reply(command,0,{},m_stub?0xff:1);
        }
    }
    catch(const std::exception&)
    {return Reply(command,0,{},1);}
}
ESP_PROGRAMMER::BYTES ESP_PROGRAMMER::Input(const BYTES& bytes)
{
    BYTES output;
    // In run mode recognize only the fixed ROM SYNC prefix. Any other bytes,
    // including binary SLIP characters, belong to the electrical UART.
    const auto prefix=BYTES{0,8,36,0,0,0,0,0,7,7,0x12,0x20};
    for(auto byte:bytes)
    {
        if(byte==0xc0)
        {
            if(!m_active&&m_receiving&&m_frame.empty())
            {m_serial.push_back(0xc0);continue;}
            if(m_receiving&&!m_frame.empty())
            {
                const bool sync=m_frame.size()==44&&m_frame[0]==0&&m_frame[1]==8;
                if(m_active&&m_readSize&&m_frame.size()==4&&Word(m_frame,0)==m_readSent)
                {auto reply=ReadNext();output.insert(output.end(),reply.begin(),reply.end());}
                else if(m_active||sync)
                {auto reply=Command(m_frame);output.insert(output.end(),reply.begin(),reply.end());}
                else
                {const auto raw=Slip(m_frame);m_serial.insert(m_serial.end(),raw.begin(),raw.end());}
            }
            m_frame.clear();m_escaped=false;m_receiving=m_active||!m_receiving;
        }
        else if(!m_receiving)
        {if(!m_active)m_serial.push_back(byte);}
        else if(m_escaped)
        {
            if(byte!=0xdc&&byte!=0xdd){m_frame.clear();m_receiving=m_escaped=false;continue;}
            m_frame.push_back(byte==0xdc?0xc0:0xdb);m_escaped=false;
        }
        else if(byte==0xdb)m_escaped=true;
        else m_frame.push_back(byte);
        if(!m_active&&m_receiving)
        {
            const auto count=m_frame.size();
            const bool match=!m_escaped&&count<=44&&(count==0
                ||(count<=prefix.size()?m_frame.back()==prefix[count-1]:m_frame.back()==0x55));
            if(!match)
            {
                auto raw=Slip(m_frame);raw.pop_back();m_serial.insert(m_serial.end(),raw.begin(),raw.end());
                if(m_escaped)m_serial.push_back(0xdb);
                m_frame.clear();m_receiving=m_escaped=false;
            }
        }
        if(m_frame.size()>65543){m_frame.clear();m_receiving=m_escaped=false;}
        if(output.size()>262144)throw std::runtime_error("ESP loader response batch exceeds bound");
    }
    if(m_serial.size()>65536)throw std::runtime_error("ESP serial receive queue exceeds bound");
    return output;
}
}
