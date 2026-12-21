/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "cortex_accelerator.h"
#include <quickjs.h>
#include <array>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>

namespace CIRCUITALIVE
{
namespace
{
struct BUFFER
{
    JSContext* context;
    JSValue buffer=JS_UNDEFINED;
    std::uint8_t* data=nullptr;
    std::size_t size=0,element=0;
    BUFFER(JSContext* c,JSValueConst value):context(c)
    {
        if(JS_IsUndefined(value))return;
        std::size_t offset=0,bytes=0,total=0;
        buffer=JS_GetTypedArrayBuffer(c,value,&offset,&bytes,&element);
        if(JS_IsException(buffer))return;
        auto* base=JS_GetArrayBuffer(c,&total,buffer);
        if(base&&offset<=total&&bytes<=total-offset){data=base+offset;size=bytes;}
    }
    ~BUFFER(){JS_FreeValue(context,buffer);}
};
struct CORE
{
    std::array<std::uint32_t,16> r;
    std::uint32_t flags;
    BUFFER &flash,&ram,&ccm,&mmio;
    bool wrote=false;
    unsigned writes=0;
    std::uint8_t* memory(std::uint32_t a,unsigned size,bool write=false)
    {
        auto at=[&](BUFFER& b,std::uint32_t base)->std::uint8_t*
        {return a>=base&&size<=b.size&&std::uint64_t(a)-base<=b.size-size?b.data+(a-base):nullptr;};
        if(auto* p=at(ram,0x20000000))return p;
        if(auto* p=at(ccm,0x10000000))return p;
        if(!write){if(auto* p=at(flash,0x08000000))return p;if(auto* p=at(flash,0))return p;
            // Read-only snapshots are valid through the caller's next hardware
            // or input deadline. Peripheral writes always return to the SoC.
            if(size<=4)for(std::size_t i=0;i+8<=mmio.size;i+=8)
            {std::uint32_t address;std::memcpy(&address,mmio.data+i,4);
                if(address>=0x40000000&&address<0x60000000&&!(address&3)
                    &&a>=address&&a-address<=4-size)return mmio.data+i+4+(a-address);}}
        return nullptr;
    }
    std::uint32_t load(std::uint8_t* p,unsigned size)
    {std::uint32_t value=0;for(unsigned i=0;i<size;++i)value|=std::uint32_t(p[i])<<(8*i);return value;}
    void store(std::uint8_t* p,unsigned size,std::uint32_t value)
    {for(unsigned i=0;i<size;++i)p[i]=value>>(8*i);wrote=true;++writes;}
    std::uint32_t nz(std::uint32_t value)
    {flags=(flags&0x3fffffff)|(value&0x80000000)|(value==0?0x40000000:0);return value;}
    std::uint32_t add(std::uint32_t a,std::uint32_t b,unsigned carry,bool set=true)
    {
        const std::uint64_t sum=std::uint64_t(a)+b+carry;const auto value=std::uint32_t(sum);
        if(set){nz(value);flags=(flags&~0x30000000)|(sum>>32?0x20000000:0)|((~(a^b)&(a^value))>>3&0x10000000);}
        return value;
    }
    bool condition(unsigned n)const
    {
        const bool N=flags>>31,Z=flags&0x40000000,C=flags&0x20000000,V=flags&0x10000000;
        switch(n){case 0:return Z;case 1:return !Z;case 2:return C;case 3:return !C;case 4:return N;case 5:return !N;
        case 6:return V;case 7:return !V;case 8:return C&&!Z;case 9:return !C||Z;case 10:return N==V;case 11:return N!=V;
        case 12:return !Z&&N==V;case 13:return Z||N!=V;case 14:return true;default:return false;}
    }
    static std::uint32_t sx(std::uint32_t value,unsigned bits)
    {return std::uint32_t(std::int32_t(value<<(32-bits))>>(32-bits));}
    static std::uint32_t ror(std::uint32_t value,unsigned n)
    {n&=31;return n?(value>>n)|(value<<(32-n)):value;}
    std::uint32_t shift(std::uint32_t v,unsigned type,unsigned n,bool immediate)
    {
        bool carry=flags&0x20000000;auto value=v;
        if(immediate&&!n){if(type==1||type==2)n=32;else if(type==3){value=(carry?0x80000000:0)|(v>>1);carry=v&1;}}
        if(n){if(type==0){carry=n<=32&&(v&(1u<<(32-std::min(32u,n))));value=n<32?v<<n:0;}
            if(type==1){carry=n<=32&&(v&(1u<<(std::min(32u,n)-1)));value=n<32?v>>n:0;}
            if(type==2){carry=v&(1u<<(std::min(32u,n)-1));value=std::uint32_t(std::int32_t(v)>>std::min(n,31u));}
            if(type==3){value=ror(v,n);carry=value>>31;}}
        flags=(flags&~0x20000000)|(carry?0x20000000:0);return value;
    }
    // No mutation is made until memory operands and cycle budget are checked.
    unsigned step(unsigned limit)
    {
        const auto pc=r[15];auto* p=memory(pc,2);if(!p)return 0;
        const auto h=load(p,2);const bool wide=(h&0xf800)>=0xe800;
        unsigned cycles=1;std::uint32_t next=pc+(wide?4:2);
        const unsigned d=h&7,n=(h>>3)&7,m=(h>>6)&7,imm=h&255;
        auto reg=[&](unsigned i){return i==15?pc+4:r[i];};
        if(!wide)
        {
            if((h&0xe000)==0){if(limit<1)return 0;
                if((h&0x1800)!=0x1800)r[d]=nz(shift(r[n],(h>>11)&3,(h>>6)&31,true));
                else{const auto b=h&0x400?m:r[m];r[d]=h&0x200?add(r[n],~b,1):add(r[n],b,0);}}
            else if((h&0xe000)==0x2000){if(limit<1)return 0;const auto a=(h>>8)&7,op=(h>>11)&3;
                if(op==0)r[a]=nz(imm);
                if(op==1)add(r[a],~imm,1);
                if(op==2)r[a]=add(r[a],imm,0);
                if(op==3)r[a]=add(r[a],~imm,1);}
            else if((h&0xfc00)==0x4000){if(limit<1)return 0;const auto op=(h>>6)&15,a=r[d],b=r[n];std::uint32_t v=0;bool assign=true;
                switch(op){case 0:v=a&b;break;case 1:v=a^b;break;case 2:case 3:case 4:case 7:v=shift(a,op==7?3:op-2,b&255,false);break;
                case 5:v=add(a,b,(flags>>29)&1);break;case 6:v=add(a,~b,(flags>>29)&1);break;case 8:nz(a&b);assign=false;break;
                case 9:v=add(0,~b,1);break;case 10:add(a,~b,1);assign=false;break;case 11:add(a,b,0);assign=false;break;
                case 12:v=a|b;break;case 13:v=a*b;break;case 14:v=a&~b;break;case 15:v=~b;break;}
                if(assign)r[d]=nz(v);}
            else if((h&0xfc00)==0x4400){const unsigned dn=(h&7)|((h>>4)&8),mn=(h>>3)&15,op=(h>>8)&3;
                const auto a=reg(dn),b=reg(mn);cycles=op==3?3:1;if(limit<cycles)return 0;
                if(op==3){if(!(b&1)||b>=0xffffffe0)return 0;if(h&0x80)r[14]=(pc+2)|1;next=b&~1u;}
                else if(op==1)add(a,~b,1);
                else{const auto value=op==0?a+b:b;if(dn==15)next=value&~1u;else r[dn]=value;}}
            else if((h&0xf800)==0x4800){cycles=2;if(limit<cycles)return 0;auto* data=memory(((pc+4)&~3u)+(imm<<2),4);if(!data)return 0;r[(h>>8)&7]=load(data,4);}
            else if((h&0xf000)==0x5000||(h&0xe000)==0x6000||(h&0xf000)==0x8000||(h&0xf000)==0x9000)
            {
                cycles=2;if(limit<cycles)return 0;unsigned size=4,rt=d;std::uint32_t address;bool read=false,sign=false;
                if((h&0xf000)==0x5000){const unsigned op=(h>>9)&7;read=op>=3;sign=op==3||op==7;
                    constexpr unsigned sizes[]={4,2,1,1,4,2,1,2};size=sizes[op];address=r[n]+r[m];}
                else if((h&0xf000)==0x9000){rt=(h>>8)&7;address=r[13]+imm*4;read=h&0x800;}
                else{size=(h&0xf000)==0x8000?2:h&0x1000?1:4;address=r[n]+((h>>6)&31)*size;read=h&0x800;}
                auto* data=memory(address,size,!read);if(!data)return 0;
                if(read){auto value=load(data,size);r[rt]=sign?sx(value,size*8):value;}else store(data,size,r[rt]);
            }
            else if((h&0xf000)==0xa000){if(limit<1)return 0;r[(h>>8)&7]=(h&0x800?r[13]:(pc+4)&~3u)+imm*4;}
            else if((h&0xff00)==0xb000){if(limit<1)return 0;r[13]+=(h&0x80?-1u:1u)*(h&127)*4;}
            else if((h&0xf500)==0xb100){if(limit<1)return 0;if((r[d]==0)==!(h&0x800))next=pc+4+((h>>3)&31)*2+((h>>9)&1)*64;}
            else if((h&0xff00)==0xb200){if(limit<1)return 0;const auto op=(h>>6)&3;r[d]=op==0?sx(r[n],16):op==1?sx(r[n],8):op==2?r[n]&65535:r[n]&255;}
            else if((h&0xf600)==0xb400||(h&0xf000)==0xc000)
            {
                const bool stack=(h&0xf600)==0xb400,read=h&0x800;const unsigned base=stack?13:(h>>8)&7;
                std::array<unsigned,16> regs{};std::array<std::uint8_t*,16> pointers{};std::array<std::uint32_t,16> values{};unsigned count=0;
                for(unsigned i=0;i<8;++i)if(h&(1u<<i))regs[count++]=i;
                if(stack&&(h&0x100))regs[count++]=read?15:14;
                cycles=1+count;if(limit<cycles)return 0;
                const auto start=stack&&!read?r[base]-count*4:r[base];
                for(unsigned i=0;i<count;++i){pointers[i]=memory(start+i*4,4,!read);if(!pointers[i])return 0;
                    values[i]=read?load(pointers[i],4):r[regs[i]];
                    if(read&&regs[i]==15&&(!(values[i]&1)||values[i]>=0xffffffe0))return 0;}
                if(stack||!read||!(h&(1u<<base)))r[base]=stack&&!read?start:r[base]+count*4;
                for(unsigned i=0;i<count;++i){if(!read)store(pointers[i],4,values[i]);else if(regs[i]==15)next=values[i]&~1u;else r[regs[i]]=values[i];}
            }
            else if((h&0xf000)==0xd000){const auto cond=(h>>8)&15;if(cond>=14||limit<1)return 0;if(condition(cond))next=pc+4+sx(imm<<1,9);}
            else if((h&0xf800)==0xe000){cycles=3;if(limit<cycles)return 0;next=pc+4+sx((h&0x7ff)<<1,12);}
            else return 0;
        }
        else
        {
            p=memory(pc+2,2);if(!p)return 0;const auto lo=load(p,2);const unsigned rn=h&15,rd=(lo>>8)&15,rm=lo&15;
            if((h&0xf800)==0xf000&&(lo&0x8000))
            {
                cycles=3;if(limit<cycles)return 0;const auto s=(h>>10)&1,j1=(lo>>13)&1,j2=(lo>>11)&1;
                if((lo&0xd000)==0x8000){const auto cond=(h>>6)&15;if(cond>=14)return 0;
                    if(condition(cond))next=pc+4+sx((s<<20)|(j2<<19)|(j1<<18)|((h&63)<<12)|((lo&2047)<<1),21);}
                else if((lo&0xd000)==0xd000||(lo&0xd000)==0x9000){next=pc+4+sx((s<<24)|((1^(j1^s))<<23)|((1^(j2^s))<<22)|((h&1023)<<12)|((lo&2047)<<1),25);if(lo&0x4000)r[14]=(pc+4)|1;}
                else return 0;
            }
            else if((h&0xfbf0)==0xf240||(h&0xfbf0)==0xf2c0){if(limit<1)return 0;const auto v=((h&15)<<12)|((h&0x400)<<1)|((lo>>4)&0x700)|(lo&255);r[rd]=h&0x80?(r[rd]&65535)|(v<<16):v;}
            else if((h&0xfbf0)==0xf200||(h&0xfbf0)==0xf2a0){if(limit<1||rd==15)return 0;const auto v=((h&0x400)<<1)|((lo>>4)&0x700)|(lo&255),a=rn==15?(pc+4)&~3u:r[rn];r[rd]=h&0x80?a-v:a+v;}
            else if((h&0xfe40)==0xe800)
            {
                if(rn==15)return 0; // Reserved PC-base forms stay in the reference decoder.
                const bool read=h&16,decrement=h&0x100,writeback=h&32;
                std::array<unsigned,16> regs{};std::array<std::uint8_t*,16> pointers{};std::array<std::uint32_t,16> values{};unsigned count=0;
                for(unsigned i=0;i<16;++i)if(lo&(1u<<i))regs[count++]=i;
                cycles=count+1;if(!count||limit<cycles)return 0;
                const auto start=decrement?r[rn]-count*4:r[rn],back=decrement?start:r[rn]+count*4;
                for(unsigned i=0;i<count;++i){pointers[i]=memory(start+i*4,4,!read);if(!pointers[i])return 0;
                    values[i]=read?load(pointers[i],4):writeback&&regs[i]==rn?back:reg(regs[i]);
                    if(read&&regs[i]==15&&(!(values[i]&1)||values[i]>=0xffffffe0))return 0;}
                if(writeback)r[rn]=back;
                for(unsigned i=0;i<count;++i){if(!read)store(pointers[i],4,values[i]);else if(regs[i]==15)next=values[i]&~1u;else r[regs[i]]=values[i];}
            }
            else if((h&0xfa00)==0xf000||(h&0xfe00)==0xea00)
            {
                const bool immediate=(h&0xf800)==0xf000,set=h&16;const unsigned op=(h>>5)&15;
                if(limit<1||(rd==15&&!set)||!(op<=4||op==8||op==10||op==11||op==13||op==14))return 0;
                const auto oldCarry=flags&0x20000000;std::uint32_t b=0;
                if(immediate){const auto encoded=((h&0x400)<<1)|((lo>>4)&0x700)|(lo&255),v=encoded&255;
                    if(!(encoded&0xc00)){switch((encoded>>8)&3){case 0:b=v;break;case 1:b=(v<<16)|v;break;case 2:b=(v<<24)|(v<<8);break;case 3:b=v*0x01010101;break;}}
                    else{b=ror(0x80|(encoded&127),(encoded>>7)&31);flags=(flags&~0x20000000)|((b>>2)&0x20000000);}}
                else b=shift(reg(rm),(lo>>4)&3,((lo>>10)&28)|((lo>>6)&3),true);
                const auto shiftCarry=flags&0x20000000;flags=(flags&~0x20000000)|oldCarry;
                const auto a=reg(rn);std::uint32_t value=0;bool logical=op<=4;
                switch(op){case 0:value=a&b;break;case 1:value=a&~b;break;case 2:value=rn==15?b:a|b;break;
                case 3:value=rn==15?~b:a|~b;break;case 4:value=a^b;break;case 8:value=add(a,b,0,set);break;
                case 10:value=add(a,b,oldCarry?1:0,set);break;case 11:value=add(a,~b,oldCarry?1:0,set);break;
                case 13:value=add(a,~b,1,set);break;case 14:value=add(b,~a,1,set);break;}
                if(set&&logical){nz(value);flags=(flags&~0x20000000)|shiftCarry;}
                if(rd!=15)r[rd]=value;
            }
            else if((h&0xfe00)==0xf800)
            {
                cycles=2;if(limit<cycles)return 0;const bool read=h&16,sign=h&0x100;const unsigned code=(h>>5)&7,rt=(lo>>12)&15;
                if((code&3)==3||rt==15||(!read&&sign))return 0;
                const unsigned size=1u<<(code&3);const auto base=rn==15?(pc+4)&~3u:r[rn];
                std::uint32_t address,back=base;bool writeback=false;
                if(h&0x80)address=base+(lo&4095);else if(rn==15)address=base-(lo&4095);
                else if(lo&0x800){const auto offset=lo&0x200?lo&255:0u-(lo&255);address=lo&0x400?base+offset:base;writeback=lo&0x100;back=base+offset;}
                else address=base+(r[rm]<<((lo>>4)&3));
                auto* data=memory(address,size,!read);if(!data)return 0;
                if(writeback)r[rn]=back;
                if(read){const auto value=load(data,size);r[rt]=sign?sx(value,size*8):value;}else store(data,size,reg(rt));
            }
            else return 0;
        }
        r[15]=next;return cycles;
    }
};
JSValue Execute(JSContext* context,JSValueConst,int argc,JSValueConst* args)
{
    if(argc!=6&&argc!=7)return JS_ThrowTypeError(context,"Expected Cortex registers, memory, flags, cycle limit and optional status snapshots");
    BUFFER regs(context,args[0]),flash(context,args[1]),ram(context,args[2]),ccm(context,args[3]),mmio(context,argc==7?args[6]:JS_UNDEFINED);
    if(JS_IsException(regs.buffer)||JS_IsException(flash.buffer)||JS_IsException(ram.buffer)||JS_IsException(ccm.buffer)||JS_IsException(mmio.buffer))return JS_EXCEPTION;
    std::uint32_t flags=0;int limit=0;
    if(!JS_IsNumber(args[4])||!JS_IsNumber(args[5])||!regs.data||regs.element!=4||regs.size!=64||!flash.data||flash.element!=1||flash.size>2*1024*1024
        ||!ram.data||ram.element!=1||ram.size>256*1024||ccm.element!=1||ccm.size>64*1024
        ||(!JS_IsUndefined(mmio.buffer)&&(mmio.element!=4||mmio.size>64||mmio.size%8))
        ||JS_ToUint32(context,&flags,args[4])<0||JS_ToInt32(context,&limit,args[5])<0||limit<0||limit>1000000)
        return JS_ThrowRangeError(context,"Invalid bounded Cortex execution buffers/state");
    const std::array<BUFFER*,5> buffers={&regs,&flash,&ram,&ccm,&mmio};
    for(unsigned i=0;i<buffers.size();++i)for(unsigned j=0;j<i;++j)
    {
        const auto& a=*buffers[i];const auto& b=*buffers[j];
        const auto first=reinterpret_cast<std::uintptr_t>(a.data),second=reinterpret_cast<std::uintptr_t>(b.data);
        if(a.size&&b.size&&(first>=second?first-second<b.size:second-first<a.size))
            return JS_ThrowRangeError(context,"Cortex register and memory buffers must not overlap");
    }
    CORE cpu{{},flags,flash,ram,ccm,mmio};std::memcpy(cpu.r.data(),regs.data,64);
    struct LOOP{std::array<std::uint32_t,16> r{};std::uint32_t flags=0;unsigned cycles=0,writes=0;bool valid=false;};
    std::array<LOOP,32> loops;
    unsigned cycles=0,count=0,loopCount=0,replacement=0;bool fallback=false;
    for(;count<100000&&cycles<unsigned(limit);++count)
    {
        const auto pc=cpu.r[15],used=cpu.step(limit-cycles);if(!used){fallback=true;break;}cycles+=used;
        if(cpu.r[15]<=pc)
        {
            unsigned index=0;
            while(index<loopCount&&loops[index].r[15]!=cpu.r[15])++index;
            if(index==loopCount){if(loopCount<loops.size())++loopCount;else{index=replacement;replacement=(replacement+1)%loops.size();}}
            auto& loop=loops[index];
            // Identical full architectural state, unchanged memory and no MMIO
            // proves this loop repeats until the caller's hardware deadline.
            if(loop.valid&&loop.writes==cpu.writes&&loop.flags==cpu.flags&&loop.r==cpu.r)
            {const auto period=cycles-loop.cycles;if(period)cycles+=(unsigned(limit)-cycles)/period*period;}
            else loop={cpu.r,cpu.flags,cycles,cpu.writes,true};
        }
    }
    if(auto* budget=static_cast<int*>(JS_GetContextOpaque(context));budget&&(*budget+=(count+63)/64)>5000)
        return JS_ThrowInternalError(context,"Cortex execution budget exceeded");
    std::memcpy(regs.data,cpu.r.data(),64);
    JSValue result=JS_NewArray(context);
    JS_SetPropertyUint32(context,result,0,JS_NewUint32(context,cycles));
    JS_SetPropertyUint32(context,result,1,JS_NewUint32(context,cpu.flags));
    JS_SetPropertyUint32(context,result,2,JS_NewBool(context,cpu.wrote));
    JS_SetPropertyUint32(context,result,3,JS_NewUint32(context,count));
    JS_SetPropertyUint32(context,result,4,JS_NewBool(context,fallback));
    return result;
}
}
void InstallCortexAccelerator(JSContext* context)
{
    JSValue global=JS_GetGlobalObject(context);
    JS_DefinePropertyValueStr(context,global,"__circuitaliveCortexRun",
        JS_NewCFunction(context,Execute,"__circuitaliveCortexRun",6),0);
    JS_FreeValue(context,global);
}
}
