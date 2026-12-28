/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "esp_8266_profile.h"
#include "../../thirdparty/picosha2/picosha2.h"
#include <algorithm>
#include <map>
#include <set>
#include <string>
namespace CIRCUITALIVE
{
namespace
{
struct SIGNATURE {const char* name;std::size_t size;std::uint64_t prefix;const char* digest;};
const SIGNATURE SIGNATURES[]={
#include "esp_8266_signatures.inc"
};
std::vector<std::uint8_t> Normalize(const std::uint8_t* code,std::size_t size)
{
    std::vector<std::uint8_t> result(code,code+size);
    for(std::size_t i=0;i<size;)
    {
        const unsigned length=(code[i]&8)?2:3;
        if(length==3&&((code[i]&15)==1||(code[i]&15)==5))
        {
            if((code[i]&15)==5)result[i]&=0x3f;
            if(i+1<size)result[i+1]=0;if(i+2<size)result[i+2]=0;
        }
        i+=length;
    }
    return result;
}
std::uint64_t Prefix(const std::uint8_t* code,std::size_t size)
{
    // Normalize at most 12 bytes on the stack before the full fingerprint.
    std::uint64_t hash=14695981039346656037ULL;
    for(std::size_t i=0;i<size;)
    {
        const unsigned length=(code[i]&8)?2:3;
        const bool relative=length==3&&((code[i]&15)==1||(code[i]&15)==5);
        for(unsigned byte=0;byte<length&&i+byte<size;++byte)
        {
            auto value=code[i+byte];
            if(relative){if(byte)value=0;else if((value&15)==5)value&=0x3f;}
            hash=(hash^value)*1099511628211ULL;
        }
        i+=length;
    }
    return hash;
}
std::uint32_t Word(const std::vector<std::uint8_t>& b,std::size_t pos)
{return b[pos]|(std::uint32_t(b[pos+1])<<8)|(std::uint32_t(b[pos+2])<<16)|(std::uint32_t(b[pos+3])<<24);}
}
nlohmann::json Esp8266NetworkSymbols(const std::vector<std::uint8_t>& flash)
{
    if(flash.size()<0x1020||flash[0x1000]!=0xe9||flash[0x1001]>32)return nlohmann::json::object();
    struct REGION {std::size_t offset,size;std::uint32_t address;};std::vector<REGION> regions;
    std::size_t pos=0x1008;
    for(unsigned i=0;i<flash[0x1001];++i)
    {
        if(pos>flash.size()||flash.size()-pos<8)return nlohmann::json::object();
        const auto address=Word(flash,pos),size=Word(flash,pos+4);pos+=8;
        if(size>flash.size()-pos)return nlohmann::json::object();
        if((address>=0x40100000&&address<0x40110000&&size<=0x40110000-address)
            ||(address>=0x40200000&&address<0x41000000&&size<=0x41000000-address))
            regions.push_back({pos,size,address});
        pos+=size;
    }
    std::map<std::string,std::set<std::uint32_t>> matches;
    std::map<std::pair<std::size_t,std::uint64_t>,std::vector<const SIGNATURE*>> index;
    std::set<std::size_t> prefixes;
    for(const auto& signature:SIGNATURES)
    {
        const auto count=std::min<std::size_t>(12,signature.size);prefixes.insert(count);
        index[{count,signature.prefix}].push_back(&signature);
    }
    for(const auto& region:regions)
        for(std::size_t offset=0;offset<region.size;++offset)
            for(const auto count:prefixes)
        {
            if(count>region.size-offset)continue;
            const auto* code=flash.data()+region.offset+offset;
            const auto found=index.find({count,Prefix(code,count)});
            if(found==index.end())continue;
            for(const auto* signature:found->second)
            {
                if(signature->size>region.size-offset)continue;
                if(picosha2::hash256_hex_string(Normalize(code,signature->size))==signature->digest)
                    matches[signature->name].insert(region.address+offset);
            }
        }
    // These short wrappers share instruction skeletons. The matched SDK
    // object layout supplies a second independent condition; never pick the
    // first byte match or infer a missing function from an offset alone.
    for(const auto& [name,anchor,delta]:std::vector<std::tuple<std::string,std::string,int>>{
        {"esp2glue_pbuf_freed","esp2glue_lwip_init",-32},
        {"wifi_set_opmode","wifi_get_opmode",0x28c},
        {"wifi_set_opmode_current","wifi_get_opmode",0x2a0},
        {"wifi_station_get_config","wifi_get_opmode",0x5e0}})
    {
        if(matches[anchor].size()!=1)return nlohmann::json::object();
        const auto expected=*matches[anchor].begin()+delta;
        if(!matches[name].contains(expected))return nlohmann::json::object();
        matches[name]={expected};
    }
    nlohmann::json result=nlohmann::json::object();std::set<std::uint32_t> used;
    for(const auto& signature:SIGNATURES)
    {
        const auto& hits=matches[signature.name];
        if(hits.size()!=1||!used.insert(*hits.begin()).second)return nlohmann::json::object();
        result[signature.name]=*hits.begin();
    }
    return result;
}
}
