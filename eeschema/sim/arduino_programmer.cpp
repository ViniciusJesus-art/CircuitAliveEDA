/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "arduino_programmer.h"
#include <algorithm>
#include <array>
#include <stdexcept>

namespace CIRCUITALIVE
{
namespace { constexpr std::size_t PAGE_BYTES=128; }
void ARDUINO_PROGRAMMER::Enter()
{
    if(Programming())return;
    m_flash=m_exchange("begin",{});
    if(m_flash.size()!=m_board.flash)throw std::runtime_error("Arduino programmer flash size does not match board");
}
void ARDUINO_PROGRAMMER::Disconnect()
{
    if(Programming())m_exchange("abort",{});
    m_input.clear();m_flash.clear();m_address=0;
}
std::vector<std::uint8_t> ARDUINO_PROGRAMMER::Input(const std::vector<std::uint8_t>& bytes)
{
    // A serial/TCP read can contain fragmented or coalesced commands. The
    // largest accepted command is one flash page, including its framing.
    if(bytes.size()>4096||m_input.size()+bytes.size()>8192)
        throw std::runtime_error("Arduino programmer input exceeds queue bounds");
    m_input.insert(m_input.end(),bytes.begin(),bytes.end());
    std::vector<std::uint8_t> out;
    while(!m_input.empty())
    {
        const auto command=m_input[0];std::size_t size=2;
        switch(command)
        {
        case 0x40:size=4;break; // SET_PARAMETER
        case 0x41:size=3;break;
        case 0x42:size=22;break;
        case 0x45:size=7;break;
        case 0x55:size=4;break;
        case 0x56:size=6;break;
        case 0x64:
            if(m_input.size()<4)return out;
            size=5+(std::size_t(m_input[1])<<8)+m_input[2];
            if(size>PAGE_BYTES+5){Disconnect();out.push_back(0x15);return out;}
            break;
        case 0x74:size=5;break;
        }
        if(m_input.size()<size)break;
        if(m_input[size-1]!=0x20)
        { m_input.erase(m_input.begin());out.push_back(0x15);continue; }
        bool ok=true;std::vector<std::uint8_t> result;
        switch(command)
        {
        case 0x30:break;
        case 0x31:result={'A','V','R',' ','S','T','K'};break;
        case 0x40:case 0x42:case 0x45:break;
        case 0x41:
            result={std::uint8_t(m_input[1]==0x80?2:m_input[1]==0x81?1:
                m_input[1]==0x82?18:m_input[1]==0x90?128:m_input[1]==0x96?1:0)};break;
        case 0x50:Enter();break;
        case 0x51:
            if(Programming()){m_exchange("commit",m_flash);m_flash.clear();}break;
        case 0x52:Enter();std::fill_n(m_flash.begin(),m_board.application,255);break;
        case 0x53:result={1};break;
        case 0x55:m_address=2*(std::size_t(m_input[1])+(std::size_t(m_input[2])<<8));break;
        case 0x56:
            result={std::uint8_t(m_input[1]==0x30&&m_input[2]==0&&m_input[3]<3
                ?m_board.signature[m_input[3]]:0)};break;
        case 0x75:result.assign(m_board.signature.begin(),m_board.signature.end());break;
        case 0x76:result={0};break;
        case 0x64:
        {
            const auto length=size-5;
            ok=Programming()&&m_input[3]=='F'&&length&&m_address<m_board.application
                &&length<=m_board.application-m_address&&(m_address%PAGE_BYTES)+length<=PAGE_BYTES;
            if(ok){std::copy_n(m_input.begin()+4,length,m_flash.begin()+m_address);m_address+=length;}
            break;
        }
        case 0x74:
        {
            const auto length=(std::size_t(m_input[1])<<8)+m_input[2];
            ok=Programming()&&m_input[3]=='F'&&length&&length<=PAGE_BYTES
                &&m_address<m_board.flash&&length<=m_board.flash-m_address;
            if(ok){result.assign(m_flash.begin()+m_address,m_flash.begin()+m_address+length);m_address+=length;}
            break;
        }
        default:ok=false;
        }
        out.push_back(0x14);out.insert(out.end(),result.begin(),result.end());out.push_back(ok?0x10:0x11);
        m_input.erase(m_input.begin(),m_input.begin()+size);
    }
    return out;
}
}
