/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include "host_bridge_protocols.h"
#include <stdexcept>
#include <algorithm>

namespace CIRCUITALIVE
{
// Internal packet transport only. USB/IP wire messages are handled by the backend.
inline std::vector<std::uint8_t> EncodeHostUSB(const HOST_USB_TRANSFER& t)
{
    if(t.data.size()>16384||t.requestedLength>16384||t.id>9007199254740991ULL
        ||static_cast<unsigned>(t.type)>8||static_cast<unsigned>(t.result)>5||t.endpoint>7||!t.packetSize||t.packetSize>1023)throw std::runtime_error("USB transfer exceeds 16 KiB");
    std::vector<std::uint8_t> out(32+t.data.size(),0);
    out[0]='C';out[1]='A';out[2]='U';out[3]=1;out[4]=static_cast<unsigned>(t.type);out[5]=static_cast<unsigned>(t.result);
    out[6]=t.address;out[7]=t.endpoint;out[8]=t.input;out[9]=t.packetSize&255;out[10]=t.packetSize>>8;
    for(unsigned i=0;i<8;++i)out[12+i]=(t.id>>(i*8))&255;
    for(unsigned i=0;i<4;++i)out[20+i]=(t.requestedLength>>(i*8))&255;
    std::copy(t.setup.begin(),t.setup.end(),out.begin()+24);std::copy(t.data.begin(),t.data.end(),out.begin()+32);
    return out;
}
inline HOST_USB_TRANSFER DecodeHostUSB(const std::vector<std::uint8_t>& bytes)
{
    if(bytes.size()<32||bytes.size()>16416||bytes[0]!='C'||bytes[1]!='A'||bytes[2]!='U'||bytes[3]!=1
        ||bytes[4]>8||bytes[5]>5||bytes[7]>15||bytes[8]>1)
        throw std::runtime_error("Invalid USB transaction packet");
    HOST_USB_TRANSFER t;t.type=static_cast<HOST_USB_TRANSFER::TYPE>(bytes[4]);t.result=static_cast<HOST_USB_TRANSFER::RESULT>(bytes[5]);
    t.address=bytes[6];t.endpoint=bytes[7];t.input=bytes[8];t.packetSize=bytes[9]|bytes[10]<<8;
    if(!t.packetSize||t.packetSize>1023)throw std::runtime_error("Invalid USB maximum packet size");
    for(unsigned i=0;i<8;++i)t.id|=std::uint64_t(bytes[12+i])<<(i*8);
    for(unsigned i=0;i<4;++i)t.requestedLength|=std::size_t(bytes[20+i])<<(i*8);
    if(t.id>9007199254740991ULL||t.requestedLength>16384)throw std::runtime_error("Invalid USB transaction size or identity");
    std::copy_n(bytes.begin()+24,8,t.setup.begin());t.data.assign(bytes.begin()+32,bytes.end());return t;
}
}
