/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "host_bridge.h"
#include "host_bridge_network.h"
#include "host_bridge_usbip.h"
#include "host_bridge_arduino.h"
#include "host_bridge_gdb.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/if_tun.h>
#include <net/if.h>
#endif
#endif

namespace CIRCUITALIVE
{
namespace
{
using CLOCK = std::chrono::steady_clock;
std::string Preview(const std::uint8_t* data,std::size_t size)
{
    static constexpr char hex[]="0123456789abcdef";std::string text;
    for(std::size_t i=0;i<std::min<std::size_t>(size,32);++i){text+=hex[data[i]>>4];text+=hex[data[i]&15];}
    return text;
}
#ifdef _WIN32
using SOCKET_HANDLE = SOCKET;
constexpr auto NO_SOCKET = INVALID_SOCKET;
void CloseSocket( SOCKET_HANDLE s ) { if(s!=NO_SOCKET)closesocket(s); }
bool WouldBlock() { const auto e=WSAGetLastError();return e==WSAEWOULDBLOCK||e==WSAEINPROGRESS||e==WSAEALREADY; }
void Nonblocking( SOCKET_HANDLE s ) { u_long one=1;if(ioctlsocket(s,FIONBIO,&one))throw std::runtime_error("Cannot set nonblocking socket"); }
#else
using SOCKET_HANDLE = int;
constexpr auto NO_SOCKET = -1;
void CloseSocket( SOCKET_HANDLE s ) { if(s!=NO_SOCKET)close(s); }
bool WouldBlock() { return errno==EAGAIN||errno==EWOULDBLOCK||errno==EINPROGRESS||errno==EALREADY||errno==EINTR; }
void Nonblocking( SOCKET_HANDLE s ) { if(fcntl(s,F_SETFL,fcntl(s,F_GETFL)|O_NONBLOCK)<0)throw std::runtime_error("Cannot set nonblocking socket"); }
#endif
void LowLatency( SOCKET_HANDLE socket )
{
    // UART bridges send short, interactive records. Nagle plus delayed ACKs
    // otherwise holds subsequent bytes for tens of milliseconds on localhost.
    const int enabled=1;
    if(setsockopt(socket,IPPROTO_TCP,TCP_NODELAY,reinterpret_cast<const char*>(&enabled),sizeof(enabled)))
        throw std::runtime_error("Cannot configure low-latency TCP socket");
}
sockaddr_in Address( const std::string& ip, unsigned port )
{
    sockaddr_in a{};a.sin_family=AF_INET;a.sin_port=htons(static_cast<unsigned short>(port));
    if(inet_pton(AF_INET,ip.c_str(),&a.sin_addr)!=1)throw std::runtime_error("Host Bridge requires a numeric IPv4 address");
    return a;
}
class SOCKET_BACKEND final : public HOST_BACKEND
{
    SOCKET_HANDLE socket=NO_SOCKET,listener=NO_SOCKET;
    HOST_CONNECTION_CONFIG config;
    bool connecting=false;
    std::string endpoint;
    std::array<std::uint8_t,65535> buffer;
    bool Ready()
    {
        if(listener!=NO_SOCKET&&socket==NO_SOCKET){socket=accept(listener,nullptr,nullptr);
            if(socket!=NO_SOCKET){Nonblocking(socket);LowLatency(socket);}else if(!WouldBlock())throw std::runtime_error("Socket accept failed");}
        if(connecting){fd_set ready,errors;FD_ZERO(&ready);FD_ZERO(&errors);FD_SET(socket,&ready);FD_SET(socket,&errors);timeval wait{};
            const auto n=select(int(socket)+1,nullptr,&ready,&errors,&wait);if(n<0)throw std::runtime_error("Socket connect failed");
            if(n){int error=0;
#ifdef _WIN32
                int size=sizeof(error);
#else
                socklen_t size=sizeof(error);
#endif
                if(getsockopt(socket,SOL_SOCKET,SO_ERROR,reinterpret_cast<char*>(&error),&size)||error)throw std::runtime_error("Socket connection refused");
                connecting=false;
            }
        }
        return socket!=NO_SOCKET&&!connecting;
    }
public:
    ~SOCKET_BACKEND() override { CloseSocket(socket);CloseSocket(listener); }
    void Open( const HOST_CONNECTION_CONFIG& c ) override
    {
        config=c;const bool udp=c.transport=="udp";
        socket=::socket(AF_INET,udp?SOCK_DGRAM:SOCK_STREAM,0);if(socket==NO_SOCKET)throw std::runtime_error("Cannot create host socket");
        Nonblocking(socket);
        if(!udp&&c.transport!="tcp-server")LowLatency(socket);
        if(c.transport=="tcp-server"||c.localPort){const auto a=Address(c.transport=="tcp-server"?c.address:"0.0.0.0",c.transport=="tcp-server"?c.port:c.localPort);
#ifndef _WIN32
            const int one=1;setsockopt(socket,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one));
#else
            const BOOL one=TRUE;setsockopt(socket,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&one),sizeof(one));
#endif
            if(bind(socket,reinterpret_cast<const sockaddr*>(&a),sizeof(a)))throw std::runtime_error("Cannot bind host socket");}
        if(c.transport=="tcp-server"){
            if(listen(socket,1))throw std::runtime_error("Cannot listen on host socket");
            listener=socket;socket=NO_SOCKET;
        }else{const auto a=Address(c.address,c.port);if(connect(socket,reinterpret_cast<const sockaddr*>(&a),sizeof(a))){
                if(!WouldBlock())throw std::runtime_error("Cannot connect host socket");
                connecting=true;}}
        endpoint=c.address+":"+std::to_string(c.port);
    }
    std::optional<std::vector<std::uint8_t>> Read() override
    {
        if(!Ready())return {};
        const auto n=recv(socket,reinterpret_cast<char*>(buffer.data()),int(buffer.size()),0);
        if(n<0){if(WouldBlock())return {};throw std::runtime_error("Socket receive failed");}
        if(!n&&config.transport!="udp"){
            throw std::runtime_error("Socket peer disconnected");}
        return std::vector<std::uint8_t>(buffer.begin(),buffer.begin()+n);
    }
    std::optional<std::size_t> Write( const std::uint8_t* data,std::size_t size ) override
    {
        if(!Ready())return {};
        const auto n=send(socket,reinterpret_cast<const char*>(data),int(size),
#ifdef MSG_NOSIGNAL
            MSG_NOSIGNAL
#else
            0
#endif
        );
        if(n<0){if(WouldBlock())return {};throw std::runtime_error("Socket send failed");}return n;
    }
    std::string State() const override { return connecting?"connecting":socket==NO_SOCKET?"listening":"connected"; }
    std::string Endpoint() const override { return endpoint; }

};

class SERIAL_BACKEND final : public HOST_BACKEND
{
    std::string endpoint;
    std::array<std::uint8_t,65535> buffer;
#ifdef _WIN32
    HANDLE handle=INVALID_HANDLE_VALUE;
#else
    int handle=-1,slave=-1;
    bool packet=false;
#endif
public:
    ~SERIAL_BACKEND() override
    {
#ifdef _WIN32
        if(handle!=INVALID_HANDLE_VALUE)CloseHandle(handle);
#else
        if(handle>=0)close(handle);
        if(slave>=0)close(slave);
#endif
    }
    void Open( const HOST_CONNECTION_CONFIG& c ) override
    {
        endpoint=c.endpoint;
#ifdef _WIN32
        if(c.transport=="pty")throw std::runtime_error("Virtual COM creation requires an installed virtual serial driver; select its CircuitAlive COM endpoint");
        if(c.transport=="tap"||c.transport=="tun")throw std::runtime_error("TAP/TUN requires a separate Windows network backend");
        const auto path=std::string("\\\\.\\")+c.endpoint;
        handle=CreateFileA(path.c_str(),GENERIC_READ|GENERIC_WRITE,0,nullptr,OPEN_EXISTING,0,nullptr);
        if(handle==INVALID_HANDLE_VALUE)throw std::runtime_error("Cannot open COM port (missing, busy or access denied)");
        DCB dcb{};dcb.DCBlength=sizeof(dcb);if(!GetCommState(handle,&dcb))throw std::runtime_error("Cannot read COM settings");
        dcb.BaudRate=c.baud;dcb.ByteSize=BYTE(c.dataBits);dcb.Parity=c.parity=="even"?EVENPARITY:c.parity=="odd"?ODDPARITY:NOPARITY;
        dcb.fBinary=TRUE;dcb.fParity=c.parity!="none";dcb.StopBits=c.stopBits==2?TWOSTOPBITS:c.stopBits==1.5?ONE5STOPBITS:ONESTOPBIT;
        dcb.fOutxCtsFlow=c.flow=="rtscts";dcb.fOutxDsrFlow=FALSE;dcb.fDsrSensitivity=FALSE;dcb.fDtrControl=DTR_CONTROL_ENABLE;
        dcb.fRtsControl=c.flow=="rtscts"?RTS_CONTROL_HANDSHAKE:RTS_CONTROL_ENABLE;dcb.fInX=dcb.fOutX=c.flow=="xonxoff";
        dcb.fAbortOnError=FALSE;dcb.fNull=FALSE;dcb.fErrorChar=FALSE;
        COMMTIMEOUTS limits{};limits.ReadIntervalTimeout=MAXDWORD;limits.WriteTotalTimeoutConstant=20;
        if(!SetCommState(handle,&dcb)||!SetCommTimeouts(handle,&limits))throw std::runtime_error("Cannot configure COM port");
#else
#ifdef __linux__
        if(c.transport=="tap"||c.transport=="tun"){
            handle=open("/dev/net/tun",O_RDWR|O_NONBLOCK|O_CLOEXEC);if(handle<0)throw std::runtime_error("Cannot open /dev/net/tun");
            ifreq request{};request.ifr_flags=(c.transport=="tap"?IFF_TAP:IFF_TUN)|IFF_NO_PI;
            if(c.endpoint.size()>=IFNAMSIZ)throw std::runtime_error("Invalid TAP interface name");
            std::copy(c.endpoint.begin(),c.endpoint.end(),request.ifr_name);
            if(ioctl(handle,TUNSETIFF,&request)<0)throw std::runtime_error("Cannot attach TAP (preconfigure interface ownership/permissions)");
            endpoint=request.ifr_name;packet=true;return;
        }
#endif
        if(c.transport=="pty"){
            handle=posix_openpt(O_RDWR|O_NOCTTY|O_NONBLOCK|O_CLOEXEC);
            if(handle<0||grantpt(handle)||unlockpt(handle))throw std::runtime_error("Cannot create PTY");
            std::array<char,512> name{};if(ptsname_r(handle,name.data(),name.size()))throw std::runtime_error("Cannot obtain PTY name");
            endpoint=name.data();slave=open(endpoint.c_str(),O_RDWR|O_NOCTTY|O_NONBLOCK|O_CLOEXEC);
            if(slave<0)throw std::runtime_error("Cannot initialize PTY slave");
        }else{
            handle=open(c.endpoint.c_str(),O_RDWR|O_NOCTTY|O_NONBLOCK|O_CLOEXEC);
            if(handle<0)throw std::runtime_error("Cannot open serial port (missing, busy or access denied)");
            if(ioctl(handle,TIOCEXCL)<0)throw std::runtime_error("Cannot reserve serial port exclusively");
        }
        const int tty=slave>=0?slave:handle;termios settings{};
        if(tcgetattr(tty,&settings))throw std::runtime_error("Cannot read serial settings");
        cfmakeraw(&settings);settings.c_cflag&=~(CSIZE|PARENB|PARODD|CSTOPB);
        // A PTY transports already decoded bytes; its termios framing need not
        // match the electrical UART. Many PTY drivers only accept raw 8N1.
        settings.c_cflag|=CLOCAL|CREAD|(slave>=0?CS8:c.dataBits==5?CS5:c.dataBits==6?CS6:c.dataBits==7?CS7:CS8);
        if(slave<0&&c.parity!="none")settings.c_cflag|=PARENB|(c.parity=="odd"?PARODD:0);
        if(slave<0&&c.stopBits!=1)settings.c_cflag|=CSTOPB;
#ifdef CRTSCTS
        settings.c_cflag&=~CRTSCTS;if(c.flow=="rtscts"&&slave<0)settings.c_cflag|=CRTSCTS;
#endif
        settings.c_iflag&=~(IXON|IXOFF|IXANY);if(c.flow=="xonxoff")settings.c_iflag|=IXON|IXOFF;
        const std::map<unsigned,speed_t> rates={{50,B50},{75,B75},{110,B110},{300,B300},{600,B600},{1200,B1200},{2400,B2400},
            {4800,B4800},{9600,B9600},{19200,B19200},{38400,B38400},{57600,B57600},{115200,B115200},{230400,B230400},
            {460800,B460800},{500000,B500000},{576000,B576000},{921600,B921600},{1000000,B1000000}};
        if(slave<0&&!rates.contains(c.baud))throw std::runtime_error("Serial baud rate is not supported by this backend");
        const auto speed=rates.contains(c.baud)?rates.at(c.baud):B115200;
        cfsetispeed(&settings,speed);cfsetospeed(&settings,speed);settings.c_cc[VMIN]=settings.c_cc[VTIME]=0;
        if(tcsetattr(tty,TCSANOW,&settings))throw std::runtime_error("Cannot configure serial port");
#endif
    }
    std::optional<std::vector<std::uint8_t>> Read() override
    {
#ifdef _WIN32
        COMSTAT state{};DWORD errors=0,count=0;
        if(!ClearCommError(handle,&errors,&state))throw std::runtime_error("COM device disconnected");
        if(!state.cbInQue)return {};
        if(!ReadFile(handle,buffer.data(),std::min<DWORD>(DWORD(buffer.size()),state.cbInQue),&count,nullptr))throw std::runtime_error("COM read failed");
#else
        const auto count=read(handle,buffer.data(),buffer.size());if(count<0){if(WouldBlock())return {};throw std::runtime_error("Serial/TAP device disconnected");}
#endif
        if(!count)return {};
        return std::vector<std::uint8_t>(buffer.begin(),buffer.begin()+count);
    }
    std::optional<std::size_t> Write( const std::uint8_t* bytes,std::size_t size ) override
    {
#ifdef _WIN32
        DWORD count=0;if(!WriteFile(handle,bytes,DWORD(size),&count,nullptr))throw std::runtime_error("COM write failed");
#else
        const auto count=write(handle,bytes,size);if(count<0){if(WouldBlock())return {};throw std::runtime_error("Serial/TAP write failed");}
        if(packet&&std::size_t(count)!=size)throw std::runtime_error("Partial TAP packet write");
#endif
        return count;
    }
    std::string State() const override { return "connected"; }
    std::string Endpoint() const override { return endpoint; }
    std::optional<unsigned> SerialBaud() const override
    {
#ifndef _WIN32
        if(slave<0)return {};
        termios settings{};if(tcgetattr(slave,&settings))return {};
        const std::map<speed_t,unsigned> rates={{B300,300},{B600,600},{B1200,1200},{B2400,2400},
            {B4800,4800},{B9600,9600},{B19200,19200},{B38400,38400},{B57600,57600},{B115200,115200},
            {B230400,230400},{B460800,460800},{B500000,500000},{B576000,576000},{B921600,921600},{B1000000,1000000}};
        const auto found=rates.find(cfgetospeed(&settings));if(found!=rates.end())return found->second;
#endif
        return {};
    }
};
}

struct HOST_BRIDGE::IMPL
{
    struct CHANNEL
    {
        HOST_CONNECTION_CONFIG config;HOST_CONNECTION_STATUS status;
        std::deque<std::vector<std::uint8_t>> tx,rx;
        std::unique_ptr<HOST_BACKEND> backend;
        CLOCK::time_point retry{};
        std::size_t txOffset=0,rxOffset=0;
        bool authorized=false,wanted=true,resetRequested=false;
    };
    mutable std::mutex mutex;
    std::condition_variable wake;
    bool quit=false,paused=false,clockStarted=false;
    CLOCK::time_point epoch=CLOCK::now();double origin=0,lastTime=0;
    std::map<std::string,FACTORY> factories;
    std::map<std::string,CHANNEL> channels;
    std::thread thread;
#ifdef _WIN32
    IMPL(){WSADATA data{};if(WSAStartup(MAKEWORD(2,2),&data))throw std::runtime_error("Cannot initialize Winsock");}
    ~IMPL(){WSACleanup();}
#endif
    void Run()
    {
        for(;;){
            {std::unique_lock lock(mutex);if(quit)return;}
            for(auto& [id,c]:channels){
                try{
                    bool wanted,reset;
                    {std::lock_guard lock(mutex);wanted=c.wanted;reset=c.resetRequested;c.resetRequested=false;}
                    if(reset||!wanted){
                        c.backend.reset();c.retry={};
                        std::lock_guard lock(mutex);
                        c.status.dropped+=c.status.queuedTx+c.status.queuedRx;
                        c.tx.clear();c.rx.clear();c.txOffset=c.rxOffset=0;c.status.queuedTx=c.status.queuedRx=0;
                        c.status.state=wanted?"opening":"closed";
                    }
                    if(!wanted)continue;
                    if(!c.backend){
                        // Deliver bytes already received before opening a new
                        // connection. A peer FIN must not erase its final reply.
                        {std::lock_guard lock(mutex);if(!c.rx.empty())continue;}
                        if(CLOCK::now()<c.retry)continue;
                        const auto factory=factories.find(c.config.transport);
                        if(factory==factories.end()){
                            std::lock_guard lock(mutex);c.status.state="unavailable";
                            c.status.error=c.config.transport=="usb"?"USB requires a firmware controller bridge and a Raw Gadget/GadgetFS or Windows UDE driver backend":
                                c.config.transport=="wifi"?"Wi-Fi requires an emulated MCU and radio backend; Ethernet alone does not emulate Wi-Fi":"No registered backend for this transport";
                            c.retry=CLOCK::time_point::max();continue;}
                        c.backend=factory->second();if(!c.backend)throw std::runtime_error("Host backend factory returned no instance");c.backend->Open(c.config);
                        std::lock_guard lock(mutex);c.status.error.clear();
                    }
                    double accepted;bool isPaused;{std::lock_guard lock(mutex);accepted=lastTime;isPaused=paused;}
                    c.backend->Pause(isPaused);
                    c.backend->Synchronize(accepted);
                    auto received=c.backend->Read();
                    {std::lock_guard lock(mutex);c.status.state=c.backend->State();c.status.endpoint=c.backend->Endpoint();
                        if(const auto error=c.backend->LastError();!error.empty())c.status.error=error;
                        if(received){
                            if(received->size()>c.config.queueBytes-c.status.queuedRx||c.rx.size()>=1024){c.status.dropped+=received->size();c.status.error="Receive queue overflow";}
                            else{c.status.lastRx=Preview(received->data(),received->size());c.status.received+=received->size();c.status.queuedRx+=received->size();c.rx.push_back(std::move(*received));}}}
                    // Drain a bounded burst per channel. A single byte per
                    // service tick would throttle a UART to roughly 1 kB/s.
                    std::size_t burst=0;
                    for(unsigned packets=0;packets<64&&burst<65536;++packets){
                        std::vector<std::uint8_t> outgoing;
                        {std::lock_guard lock(mutex);if(c.tx.empty())break;
                            outgoing.assign(c.tx.front().begin()+c.txOffset,c.tx.front().end());}
                        const auto written=c.backend->Write(outgoing.data(),outgoing.size());if(!written)break;const auto sent=*written;
                        if(sent>outgoing.size())throw std::runtime_error("Invalid host backend write result");
                        burst+=sent;
                        std::lock_guard lock(mutex);c.txOffset+=sent;c.status.transmitted+=sent;c.status.queuedTx-=sent;
                        if(sent)c.status.lastTx=Preview(outgoing.data(),sent);
                        if(c.txOffset==c.tx.front().size()){c.tx.pop_front();c.txOffset=0;}
                        if(!sent)break;
                    }
                }catch(const std::exception& error){
                    c.backend.reset();std::lock_guard lock(mutex);c.status.state=c.config.reconnect?"retrying":"disconnected";c.status.error=error.what();
                    c.status.dropped+=c.status.queuedTx;c.tx.clear();c.txOffset=0;c.status.queuedTx=0;
                    c.retry=c.config.reconnect?CLOCK::now()+std::chrono::seconds(1):CLOCK::time_point::max();
                }
            }
            std::unique_lock lock(mutex);wake.wait_for(lock,std::chrono::milliseconds(1),[&]{return quit;});if(quit)return;
        }
    }
};

HOST_BRIDGE::HOST_BRIDGE():m_impl(std::make_unique<IMPL>())
{
    RegisterBackend("nat",CreateNatBackend);
    RegisterBackend("usb",CreateUsbIpBackend);
    RegisterBackend("gdb",CreateGdbBackend);
    RegisterBackend("arduino",[]{return CreateArduinoBackend(std::make_unique<SERIAL_BACKEND>());});
    RegisterBackend("esp",[]{return CreateEspSerialBackend();});
    for(const auto* kind:{"pty","serial","virtual-com","tap","tun"})RegisterBackend(kind,[]{return std::make_unique<SERIAL_BACKEND>();});
    for(const auto* kind:{"tcp-client","tcp-server","udp"})RegisterBackend(kind,[]{return std::make_unique<SOCKET_BACKEND>();});
}
HOST_BRIDGE::~HOST_BRIDGE(){Stop();}
void HOST_BRIDGE::RegisterBackend(const std::string& name,FACTORY factory)
{
    if(m_impl->thread.joinable())throw std::runtime_error("Register host backends before Activate");
    if(name.empty()||!factory||!m_impl->factories.emplace(name,std::move(factory)).second)throw std::runtime_error("Invalid or duplicate host backend");
}
void HOST_BRIDGE::Validate(const HOST_CONNECTION_CONFIG& c)
{
    const auto controls=[](const std::string& value){return std::any_of(value.begin(),value.end(),[](unsigned char ch){return ch<32||ch==127;});};
    if(controls(c.id)||controls(c.transport)||controls(c.endpoint)||controls(c.address)
       ||c.contextJson.size()>16384||!nlohmann::json::parse(c.contextJson).is_object())
        throw std::runtime_error("Invalid Host Bridge configuration");
    if(c.id.empty()||c.id.size()>256||c.endpoint.size()>1024||c.address.size()>256||c.transport.empty()||c.transport.size()>64
       ||c.endpoint.find('\0')!=std::string::npos||c.queueBytes<256||c.queueBytes>1048576||!c.baud||c.baud>1000000||c.dataBits<5||c.dataBits>8
       ||(c.parity!="none"&&c.parity!="even"&&c.parity!="odd")||(c.flow!="none"&&c.flow!="rtscts"&&c.flow!="xonxoff")
       ||(c.stopBits!=1&&c.stopBits!=1.5&&c.stopBits!=2)||(c.stopBits==1.5&&c.dataBits!=5)||c.port>65535||c.localPort>65535)
        throw std::runtime_error("Invalid Host Bridge configuration");
    if((c.transport=="serial"||c.transport=="virtual-com"||c.transport=="tap"||c.transport=="tun")&&c.endpoint.empty())throw std::runtime_error("Select a host device/interface");
    if(c.transport=="usb"&&(c.address!="127.0.0.1"||c.queueBytes<16416))throw std::runtime_error("USB/IP requires localhost and at least 16416 queue bytes");
    if(c.transport=="nat")ValidateHostNetwork(c);
    if(c.transport=="gdb"&&(c.address!="127.0.0.1"||!c.port||c.localPort||!c.endpoint.empty()||c.queueBytes<32768))
        throw std::runtime_error("GDB requires a fixed localhost TCP port and bounded debug queues");
    if(c.transport=="arduino"&&(c.address!="127.0.0.1"||c.port||c.localPort||c.queueBytes<8192))
        throw std::runtime_error("Arduino programming requires an OS-assigned localhost port and bounded serial queues");
    if(c.transport=="esp"&&(c.address!="127.0.0.1"||c.port||c.localPort||!c.endpoint.empty()||c.queueBytes<65536))
        throw std::runtime_error("ESP programming requires an OS-assigned localhost serial port and bounded queues");
    if(c.transport=="tcp-client"||c.transport=="tcp-server"||c.transport=="udp"||c.transport=="usb"){
        Address(c.address,c.port);if(!c.port)throw std::runtime_error("Host socket port must be 1..65535");}
}
std::string HOST_BRIDGE::AccessKey(const HOST_CONNECTION_CONFIG& c)
{
    Validate(c);
    // Include every effective permission/configuration field. JSON provides an
    // unambiguous, canonical encoding; a model cannot inject an extra grant.
    return nlohmann::json{{"id",c.id},{"transport",c.transport},{"endpoint",c.endpoint},
        {"address",c.address},{"port",c.port},{"local_port",c.localPort},
        {"baud",c.baud},{"data_bits",c.dataBits},{"parity",c.parity},
        {"stop_bits",c.stopBits},{"flow",c.flow},{"reconnect",c.reconnect},{"auto_open",c.autoOpen},
        {"queue_bytes",c.queueBytes},{"context",nlohmann::json::parse(c.contextJson)}}.dump();
}
void HOST_BRIDGE::Configure(const std::vector<HOST_CONNECTION_CONFIG>& configs,const std::vector<std::string>& grants)
{
    Stop();if(configs.size()>32)throw std::runtime_error("At most 32 host connections per solver");
    if(grants.size()>32||std::any_of(grants.begin(),grants.end(),[](const auto& key){return key.size()>32768;}))
        throw std::runtime_error("Invalid host access grants");
    const std::set<std::string> allowed(grants.begin(),grants.end());
    std::map<std::string,IMPL::CHANNEL> channels;
    for(const auto& c:configs){const auto key=AccessKey(c);IMPL::CHANNEL channel;channel.config=c;channel.status.id=c.id;channel.status.transport=c.transport;
        channel.authorized=allowed.contains(key);channel.status.state=channel.authorized?"opening":"blocked";
        channel.wanted=c.autoOpen;
        if(!channel.authorized)channel.status.error="External connection requires authorization";
        if(!channels.emplace(c.id,std::move(channel)).second)throw std::runtime_error("Duplicate host connection ID");}
    {std::lock_guard lock(m_impl->mutex);m_impl->channels=std::move(channels);m_impl->quit=false;m_impl->paused=false;m_impl->clockStarted=false;
        m_impl->origin=m_impl->lastTime=0;m_impl->epoch=CLOCK::now();}
}
void HOST_BRIDGE::Activate()
{
    std::lock_guard lock(m_impl->mutex);
    // Check the whole plan before launching any backend: no partial opens.
    for(const auto& [id,c]:m_impl->channels)if(!c.authorized)
        throw std::runtime_error("External connection requires authorization: "+id);
    if(!m_impl->channels.empty()&&!m_impl->thread.joinable()&&!m_impl->quit)m_impl->thread=std::thread([this]{m_impl->Run();});
}
void HOST_BRIDGE::Stop()
{
    {std::lock_guard lock(m_impl->mutex);m_impl->quit=true;}m_impl->wake.notify_all();
    if(m_impl->thread.joinable())m_impl->thread.join();
    std::lock_guard lock(m_impl->mutex);m_impl->channels.clear();
}
void HOST_BRIDGE::SetEnabled(const std::string& id,bool enabled)
{
    std::lock_guard lock(m_impl->mutex);auto& c=m_impl->channels.at(id);
    if(enabled&&!c.authorized)throw std::runtime_error("External connection requires authorization: "+id);
    if(c.wanted!=enabled){c.wanted=enabled;c.resetRequested=true;}
    m_impl->wake.notify_one();
}
bool HOST_BRIDGE::Send(const std::string& id,std::vector<std::uint8_t> bytes)
{
    std::lock_guard lock(m_impl->mutex);auto& c=m_impl->channels.at(id);
    if(bytes.size()>65535||bytes.size()>c.config.queueBytes-c.status.queuedTx||c.tx.size()>=1024){c.status.dropped+=bytes.size();c.status.error="Transmit queue overflow";return false;}
    c.status.queuedTx+=bytes.size();
    const bool stream=c.config.transport=="pty"||c.config.transport=="serial"||c.config.transport=="virtual-com"||c.config.transport.starts_with("tcp-");
    if(stream&&!c.tx.empty()&&c.tx.back().size()+bytes.size()<=4096)c.tx.back().insert(c.tx.back().end(),bytes.begin(),bytes.end());
    else c.tx.push_back(std::move(bytes));
    m_impl->wake.notify_one();return true;
}
bool HOST_BRIDGE::TransmitReady(const std::string& id,std::size_t required) const
{
    std::lock_guard lock(m_impl->mutex);const auto& c=m_impl->channels.at(id);
    return required<=c.config.queueBytes-c.status.queuedTx&&c.status.queuedTx<c.config.queueBytes*3/4&&c.tx.size()<768;
}
std::vector<std::uint8_t> HOST_BRIDGE::Receive(const std::string& id,std::size_t maximum)
{
    std::lock_guard lock(m_impl->mutex);auto& c=m_impl->channels.at(id);std::vector<std::uint8_t> out;
    while(!c.rx.empty()&&out.size()<maximum){const auto n=std::min(maximum-out.size(),c.rx.front().size()-c.rxOffset);
        out.insert(out.end(),c.rx.front().begin()+c.rxOffset,c.rx.front().begin()+c.rxOffset+n);c.rxOffset+=n;c.status.queuedRx-=n;
        if(c.rxOffset==c.rx.front().size()){c.rx.pop_front();c.rxOffset=0;}}
    return out;
}
std::optional<std::vector<std::uint8_t>> HOST_BRIDGE::ReceivePacket(const std::string& id)
{
    std::lock_guard lock(m_impl->mutex);auto& c=m_impl->channels.at(id);if(c.rx.empty())return {};
    if(c.rxOffset)throw std::runtime_error("Do not mix host packet and stream reads");
    auto out=std::move(c.rx.front());c.rx.pop_front();c.status.queuedRx-=out.size();return out;
}
void HOST_BRIDGE::FramingError(const std::string& id){std::lock_guard lock(m_impl->mutex);++m_impl->channels.at(id).status.framingErrors;}
void HOST_BRIDGE::ReportError(const std::string& id,const std::string& error,std::size_t dropped)
{std::lock_guard lock(m_impl->mutex);auto& state=m_impl->channels.at(id).status;state.error=error;state.dropped+=dropped;}
std::vector<HOST_CONNECTION_STATUS> HOST_BRIDGE::Status() const
{
    std::lock_guard lock(m_impl->mutex);std::vector<HOST_CONNECTION_STATUS> out;for(const auto& [id,c]:m_impl->channels)out.push_back(c.status);return out;
}
bool HOST_BRIDGE::Empty() const{std::lock_guard lock(m_impl->mutex);return m_impl->channels.empty();}
void HOST_BRIDGE::Pause(bool paused)
{
    std::lock_guard lock(m_impl->mutex);if(m_impl->paused&&!paused){m_impl->origin=m_impl->lastTime;m_impl->epoch=CLOCK::now();}m_impl->paused=paused;m_impl->wake.notify_all();
}
void HOST_BRIDGE::Synchronize(double time)
{
    std::unique_lock lock(m_impl->mutex);if(m_impl->channels.empty())return;
    if(!std::isfinite(time)||time<m_impl->lastTime-1e-12)throw std::runtime_error("Host Bridge time must be monotonic");
    if(!m_impl->clockStarted){m_impl->clockStarted=true;m_impl->origin=time;m_impl->epoch=CLOCK::now();}
    const auto target=m_impl->epoch+std::chrono::duration_cast<CLOCK::duration>(std::chrono::duration<double>(time-m_impl->origin));
    if(!m_impl->paused&&target>CLOCK::now())m_impl->wake.wait_until(lock,target,[&]{return m_impl->quit||m_impl->paused;});
    m_impl->lastTime=time;
    const auto lag=std::max(0.,std::chrono::duration<double>(CLOCK::now()-target).count());for(auto& [id,c]:m_impl->channels)c.status.lagSeconds=lag;
}
std::vector<std::string> HOST_BRIDGE::SerialPorts()
{
    std::set<std::string> ports;
#ifdef _WIN32
    std::array<char,4096> target{};for(unsigned n=1;n<=256;++n){const auto name="COM"+std::to_string(n);if(QueryDosDeviceA(name.c_str(),target.data(),DWORD(target.size())))ports.insert(name);}
#else
    std::error_code error;
    for(const auto& file:std::filesystem::directory_iterator("/dev/serial/by-id",error))ports.insert(file.path().string());
    error.clear();for(const auto& file:std::filesystem::directory_iterator("/dev",error)){
        const auto name=file.path().filename().string();if(name.starts_with("ttyUSB")||name.starts_with("ttyACM")||name.starts_with("ttyS"))ports.insert(file.path().string());}
#endif
    return {ports.begin(),ports.end()};
}
}
