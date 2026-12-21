/* USB/IP v1.1.1 server, firmware-owned descriptors and transactions.
 * Protocol: https://docs.kernel.org/usb/usbip_protocol.html
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "host_bridge_usbip.h"
#include "host_usb_transfer.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <deque>
#include <map>
#include <stdexcept>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
namespace CIRCUITALIVE
{
namespace
{
#ifdef _WIN32
using SOCKET_T=SOCKET;constexpr auto INVALID=INVALID_SOCKET;
void Close(SOCKET_T fd){if(fd!=INVALID)closesocket(fd);}
bool Again(){return WSAGetLastError()==WSAEWOULDBLOCK;}
void Nonblocking(SOCKET_T fd){u_long one=1;if(ioctlsocket(fd,FIONBIO,&one))throw std::runtime_error("Cannot make USB/IP socket nonblocking");}
constexpr int SEND_FLAGS=0;
#else
using SOCKET_T=int;constexpr int INVALID=-1;
void Close(SOCKET_T fd){if(fd>=0)close(fd);}
bool Again(){return errno==EAGAIN||errno==EWOULDBLOCK||errno==EINTR;}
void Nonblocking(SOCKET_T fd){if(fcntl(fd,F_SETFL,fcntl(fd,F_GETFL)|O_NONBLOCK)<0)throw std::runtime_error("Cannot make USB/IP socket nonblocking");}
constexpr int SEND_FLAGS=MSG_NOSIGNAL;
#endif
using BYTES=std::vector<std::uint8_t>;
std::uint32_t BE(const BYTES& p,std::size_t at,unsigned size=4)
{std::uint32_t v=0;for(unsigned i=0;i<size;i++)v=(v<<8)|p.at(at+i);return v;}
void Put(BYTES& p,std::size_t at,std::uint32_t v,unsigned size=4)
{for(unsigned i=0;i<size;i++)p.at(at+size-1-i)=(v>>(i*8))&255;}
std::atomic<std::uint32_t> nextCookie{0};
class USBIP_BACKEND final:public HOST_BACKEND
{
    SOCKET_T listener=INVALID,peer=INVALID;
    HOST_CONNECTION_CONFIG config;
    std::uint64_t cookie=0,probeId=0;
    unsigned serial=1,stage=0;
    bool imported=false,closeAfterWrite=false;
    BYTES device,descriptor,receive,send;
    std::size_t sent=0;
    std::deque<HOST_USB_TRANSFER> requests;
    struct URB{unsigned sequence;bool input;std::size_t length;};
    std::map<std::uint64_t,URB> pending;
    std::vector<std::array<std::uint8_t,4>> interfaces;
    std::map<unsigned,unsigned> packetSizes;
    std::string state="awaiting-firmware-descriptors",error;
    std::uint64_t Id(){return cookie|serial++;}
    void Event(HOST_USB_TRANSFER::TYPE type)
    {HOST_USB_TRANSFER r;r.type=type;r.id=Id();requests.push_back(r);}
    void Probe(unsigned type,unsigned length)
    {
        HOST_USB_TRANSFER r;r.type=HOST_USB_TRANSFER::TYPE::SETUP;r.id=probeId=Id();r.input=true;r.requestedLength=length;
        r.setup={128,6,0,static_cast<std::uint8_t>(type),0,0,static_cast<std::uint8_t>(length),static_cast<std::uint8_t>(length>>8)};
        requests.push_back(r);
    }
    void Listen()
    {
        listener=::socket(AF_INET,SOCK_STREAM,0);if(listener==INVALID)throw std::runtime_error("Cannot create USB/IP listener");
        Nonblocking(listener);
#ifdef _WIN32
        const BOOL one=TRUE;setsockopt(listener,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&one),sizeof(one));
#else
        const int one=1;setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one));
#endif
        sockaddr_in address{};address.sin_family=AF_INET;address.sin_port=htons(config.port);
        if(inet_pton(AF_INET,config.address.c_str(),&address.sin_addr)!=1
            ||bind(listener,reinterpret_cast<sockaddr*>(&address),sizeof(address))||listen(listener,4))
            throw std::runtime_error("Cannot bind USB/IP listener");
        state="listening";
    }
    BYTES Record()const
    {
        BYTES bytes(312,0);const std::string path="/circuitalive/usb/1-1";
        std::copy(path.begin(),path.end(),bytes.begin());bytes[256]='1';bytes[257]='-';bytes[258]='1';
        Put(bytes,288,1);Put(bytes,292,1);Put(bytes,296,2); // Full-speed software device.
        Put(bytes,300,device[8]|device[9]<<8,2);Put(bytes,302,device[10]|device[11]<<8,2);
        Put(bytes,304,device[12]|device[13]<<8,2);
        bytes[306]=device[4];bytes[307]=device[5];bytes[308]=device[6];bytes[309]=descriptor[5];
        bytes[310]=device[17];bytes[311]=interfaces.size();return bytes;
    }
    void Queue(BYTES bytes)
    {
        if(send.size()-sent+bytes.size()>262144)throw std::runtime_error("USB/IP output queue overflow");
        if(sent){send.erase(send.begin(),send.begin()+sent);sent=0;}
        send.insert(send.end(),bytes.begin(),bytes.end());
    }
    void Reply(unsigned command,unsigned sequence,int status,const BYTES& data={},std::size_t actual=0)
    {
        BYTES bytes(48,0);Put(bytes,0,command);Put(bytes,4,sequence);Put(bytes,20,static_cast<std::uint32_t>(status));
        if(command==3){Put(bytes,24,actual);Put(bytes,32,0xffffffff);}
        bytes.insert(bytes.end(),data.begin(),data.end());Queue(std::move(bytes));
    }
    void DropPeer()
    {
        requests.clear();if(imported)Event(HOST_USB_TRANSFER::TYPE::DISCONNECT);
        Close(peer);peer=INVALID;pending.clear();receive.clear();send.clear();sent=0;
        imported=closeAfterWrite=false;state="listening";
    }
    void Parse()
    {
        for(unsigned budget=0;budget<32&&!closeAfterWrite;++budget)
        {
            if(!imported)
            {
                if(receive.size()<8)return;
                if(BE(receive,0,2)!=0x111||BE(receive,4))throw std::runtime_error("Invalid USB/IP negotiation");
                const auto op=BE(receive,2,2);const auto length=op==0x8003?40u:8u;
                if(receive.size()<length)return;
                BYTES reply(8,0);Put(reply,0,0x111,2);Put(reply,2,op&0x7fff,2);
                if(op==0x8005){reply.resize(12);Put(reply,8,1);const auto record=Record();reply.insert(reply.end(),record.begin(),record.end());
                    for(const auto& usbInterface:interfaces)reply.insert(reply.end(),usbInterface.begin(),usbInterface.end());closeAfterWrite=true;}
                else if(op==0x8003){
                    BYTES bus(32,0);bus[0]='1';bus[1]='-';bus[2]='1';
                    if(!std::equal(bus.begin(),bus.end(),receive.begin()+8)){Put(reply,4,1);closeAfterWrite=true;}
                    else{const auto record=Record();reply.insert(reply.end(),record.begin(),record.end());imported=true;state="connected";
                        Event(HOST_USB_TRANSFER::TYPE::CONNECT);Event(HOST_USB_TRANSFER::TYPE::RESET);}
                }else throw std::runtime_error("Unsupported USB/IP negotiation operation");
                receive.erase(receive.begin(),receive.begin()+length);Queue(std::move(reply));continue;
            }
            if(receive.size()<48)return;
            const auto command=BE(receive,0),sequence=BE(receive,4);
            if(command==2){
                const auto target=BE(receive,20);auto found=std::find_if(pending.begin(),pending.end(),[&](const auto& e){return e.second.sequence==target;});
                const bool cancelled=found!=pending.end();
                if(cancelled){HOST_USB_TRANSFER r;r.type=HOST_USB_TRANSFER::TYPE::CANCEL;r.id=found->first;requests.push_back(r);pending.erase(found);}
                Reply(4,sequence,cancelled?-104:0);receive.erase(receive.begin(),receive.begin()+48);continue;
            }
            if(command!=1)throw std::runtime_error("Unsupported USB/IP command");
            const auto direction=BE(receive,12),endpoint=BE(receive,16),size=BE(receive,24),iso=BE(receive,32);
            if(direction>1||size>16384||(iso!=0&&iso!=0xffffffff))throw std::runtime_error("USB/IP supports bounded control/bulk/interrupt URBs only");
            const std::size_t packet=48+(direction?0:size);if(receive.size()<packet)return;
            if(BE(receive,8)!=0x10001||endpoint>7||pending.size()>=128)
                Reply(3,sequence,-22);
            else{
                if(std::any_of(pending.begin(),pending.end(),[&](const auto& p){return p.second.sequence==sequence;}))throw std::runtime_error("Duplicate USB/IP sequence number");
                HOST_USB_TRANSFER r;r.id=Id();r.type=endpoint?HOST_USB_TRANSFER::TYPE::BULK:HOST_USB_TRANSFER::TYPE::SETUP;
                r.endpoint=endpoint;r.input=direction;r.requestedLength=size;
                if(endpoint){const auto found=packetSizes.find(endpoint|(direction?128:0));if(found==packetSizes.end()){Reply(3,sequence,-32);receive.erase(receive.begin(),receive.begin()+packet);continue;}r.packetSize=found->second;}std::copy_n(receive.begin()+40,8,r.setup.begin());
                if(!r.input)r.data.assign(receive.begin()+48,receive.begin()+packet);
                if(!endpoint&&((r.setup[6]|r.setup[7]<<8)!=size||r.input!=bool(r.setup[0]&128)))Reply(3,sequence,-22);
                else{pending.emplace(r.id,URB{sequence,r.input,size});requests.push_back(std::move(r));}
            }
            receive.erase(receive.begin(),receive.begin()+packet);
        }
    }
    void Poll()
    {
        if(listener==INVALID)return;
        if(peer==INVALID){peer=accept(listener,nullptr,nullptr);if(peer!=INVALID)Nonblocking(peer);else if(!Again())throw std::runtime_error("USB/IP accept failed");}
        if(peer==INVALID)return;
        try{
            if(send.size()>sent){const auto n=::send(peer,reinterpret_cast<const char*>(send.data()+sent),send.size()-sent,SEND_FLAGS);
                if(n>0)sent+=n;else if(n<0&&!Again()){DropPeer();return;}}
            if(sent==send.size()){send.clear();sent=0;if(closeAfterWrite){DropPeer();return;}}
            std::array<char,4096> buffer;const auto n=recv(peer,buffer.data(),buffer.size(),0);
            if(!n){DropPeer();return;}if(n<0){if(Again())return;DropPeer();return;}
            if(receive.size()+n>65536)throw std::runtime_error("USB/IP input queue overflow");
            receive.insert(receive.end(),buffer.begin(),buffer.begin()+n);Parse();
            if(requests.size()>256)throw std::runtime_error("USB/IP request queue overflow");
        }catch(const std::exception& failure){error=failure.what();DropPeer();} // A malformed client cannot stop firmware or another connection.
    }
public:
    ~USBIP_BACKEND()override{Close(peer);Close(listener);}
    void Open(const HOST_CONNECTION_CONFIG& c)override
    {
        config=c;cookie=std::uint64_t((nextCookie.fetch_add(1)&0xfffff)+1)<<32;
        Event(HOST_USB_TRANSFER::TYPE::CONNECT);Event(HOST_USB_TRANSFER::TYPE::RESET);Probe(1,18);
    }
    std::optional<BYTES> Read()override
    {
        Poll();if(requests.empty())return std::nullopt;
        auto packet=EncodeHostUSB(requests.front());requests.pop_front();return packet;
    }
    std::optional<std::size_t> Write(const std::uint8_t* bytes,std::size_t length)override
    {
        const auto response=DecodeHostUSB(BYTES(bytes,bytes+length));
        if(response.id==probeId){
            if(response.result!=HOST_USB_TRANSFER::RESULT::COMPLETE)throw std::runtime_error("USB firmware rejected descriptor enumeration");
            if(stage==0){
                device=response.data;if(device.size()!=18||device[0]!=18||device[1]!=1||device[7]!=64)
                    throw std::runtime_error("USB/IP requires a full-speed device with 64-byte endpoint zero");
                stage=1;Probe(2,9);
            }else if(stage==1){
                if(response.data.size()!=9||response.data[1]!=2)throw std::runtime_error("Invalid firmware USB configuration descriptor");
                const auto size=response.data[2]|response.data[3]<<8;
                if(size<9||size>4096)throw std::runtime_error("Firmware USB configuration descriptor exceeds bounds");
                stage=2;Probe(2,size);
            }else if(stage==2){
                descriptor=response.data;if(descriptor.size()<9||(descriptor[2]|descriptor[3]<<8)!=descriptor.size())throw std::runtime_error("Truncated firmware USB configuration descriptor");
                std::map<unsigned,std::array<std::uint8_t,4>> found;
                for(std::size_t at=0;at<descriptor.size();){const auto count=descriptor[at];if(count<2||count>descriptor.size()-at)throw std::runtime_error("Invalid firmware USB descriptor length");
                    if(descriptor[at+1]==4){if(count<9)throw std::runtime_error("Invalid firmware USB interface descriptor");
                        if(!descriptor[at+3])found[descriptor[at+2]]={descriptor[at+5],descriptor[at+6],descriptor[at+7],0};}
                    if(descriptor[at+1]==5){if(count<7)throw std::runtime_error("Invalid firmware USB endpoint descriptor");
                        if((descriptor[at+3]&3)==1)throw std::runtime_error("Isochronous USB/IP endpoints are not implemented");
                        const auto size=(descriptor[at+4]|descriptor[at+5]<<8)&0x7ff;
                        if(!size||size>64)throw std::runtime_error("Unsupported USB FS endpoint packet size");
                        packetSizes[descriptor[at+2]]=size;}
                    at+=count;}
                for(const auto& [n,usbInterface]:found)interfaces.push_back(usbInterface);
                if(interfaces.size()!=descriptor[4])throw std::runtime_error("Inconsistent firmware USB interface count");
                stage=3;probeId=0;Listen();
            }
        }else if(const auto found=pending.find(response.id);found!=pending.end()){
            const auto urb=found->second;
            if(response.data.size()>urb.length||response.requestedLength>urb.length)throw std::runtime_error("USB firmware exceeded its URB buffer");
            const int result=response.result==HOST_USB_TRANSFER::RESULT::COMPLETE?0:response.result==HOST_USB_TRANSFER::RESULT::STALL?-32:
                response.result==HOST_USB_TRANSFER::RESULT::TIMEOUT?-110:-104;
            Reply(3,urb.sequence,result,urb.input?response.data:BYTES{},response.requestedLength);pending.erase(found);
        }
        return length;
    }
    std::string State()const override{return state;}
    std::string LastError()const override{return error;}
    std::string Endpoint()const override{return "usbip://"+config.address+":"+std::to_string(config.port)+"/1-1";}
};
}
std::unique_ptr<HOST_BACKEND> CreateUsbIpBackend(){return std::make_unique<USBIP_BACKEND>();}
}
