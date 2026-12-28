/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
// Private loopback transport shared by Arduino upload, the Windows monitor and
// the STM32 GDB server. No named pipes or POSIX-only endpoint contract.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace CIRCUITALIVE::ARDUINO_IO
{
#ifdef _WIN32
using SOCKET_HANDLE=SOCKET;
constexpr auto INVALID=INVALID_SOCKET;
using LENGTH=int;
inline void Initialize()
{
    struct WINSOCK { WINSOCK(){WSADATA data{};if(WSAStartup(MAKEWORD(2,2),&data))throw std::runtime_error("Cannot initialize Arduino sockets");} ~WINSOCK(){WSACleanup();} };
    static WINSOCK winsock;
}
inline bool Again(){const auto e=WSAGetLastError();return e==WSAEWOULDBLOCK||e==WSAEINTR;}
inline void Close(SOCKET_HANDLE s){if(s!=INVALID)closesocket(s);}
inline void Nonblocking(SOCKET_HANDLE s){u_long one=1;if(ioctlsocket(s,FIONBIO,&one))throw std::runtime_error("Cannot configure Arduino socket");}
#else
using SOCKET_HANDLE=int;
constexpr auto INVALID=-1;
using LENGTH=socklen_t;
inline void Initialize(){}
inline bool Again(){return errno==EAGAIN||errno==EWOULDBLOCK||errno==EINTR;}
inline void Close(SOCKET_HANDLE s){if(s!=INVALID)close(s);}
inline void Nonblocking(SOCKET_HANDLE s){if(fcntl(s,F_SETFL,fcntl(s,F_GETFL)|O_NONBLOCK)<0||fcntl(s,F_SETFD,FD_CLOEXEC)<0)throw std::runtime_error("Cannot configure Arduino socket");}
#endif
inline int Send(SOCKET_HANDLE s,const std::uint8_t* bytes,std::size_t count)
{
#ifdef _WIN32
    return send(s,reinterpret_cast<const char*>(bytes),static_cast<int>(count),0);
#else
    return static_cast<int>(send(s,bytes,count,MSG_NOSIGNAL));
#endif
}
inline int Receive(SOCKET_HANDLE s,std::uint8_t* bytes,std::size_t count)
{return static_cast<int>(recv(s,reinterpret_cast<char*>(bytes),static_cast<int>(count),0));}
inline void NoDelay(SOCKET_HANDLE s)
{const int one=1;setsockopt(s,IPPROTO_TCP,TCP_NODELAY,reinterpret_cast<const char*>(&one),sizeof(one));}
inline unsigned Port(const std::string& endpoint)
{
    if(!endpoint.starts_with("127.0.0.1:"))throw std::runtime_error("Arduino connection must use IPv4 localhost");
    std::size_t used=0;const auto number=std::stoul(endpoint.substr(10),&used);
    if(!number||number>65535||used!=endpoint.size()-10)throw std::runtime_error("Invalid Arduino localhost port");
    return static_cast<unsigned>(number);
}
inline SOCKET_HANDLE Listen(unsigned& port)
{
    Initialize();const auto s=socket(AF_INET,SOCK_STREAM,0);
    if(s==INVALID)throw std::runtime_error("Cannot create localhost TCP listener");
    try
    {
        Nonblocking(s);sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);address.sin_port=htons(static_cast<unsigned short>(port));
        if(bind(s,reinterpret_cast<sockaddr*>(&address),sizeof(address))||listen(s,1))throw std::runtime_error("Cannot bind localhost TCP listener (port in use or unavailable)");
        LENGTH size=sizeof(address);
        if(getsockname(s,reinterpret_cast<sockaddr*>(&address),&size))throw std::runtime_error("Cannot obtain localhost TCP port");
        port=ntohs(address.sin_port);return s;
    }
    catch(...){Close(s);throw;}
}
inline SOCKET_HANDLE Connect(const std::string& endpoint)
{
    const auto port=Port(endpoint);Initialize();const auto s=socket(AF_INET,SOCK_STREAM,0);
    if(s==INVALID)throw std::runtime_error("Cannot create Arduino connection");
    try
    {
        Nonblocking(s);sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);address.sin_port=htons(static_cast<unsigned short>(port));
        if(connect(s,reinterpret_cast<sockaddr*>(&address),sizeof(address)))
        {
#ifdef _WIN32
            if(!Again())throw std::runtime_error("Cannot connect Arduino localhost socket");
            WSAPOLLFD fd{s,POLLWRNORM,0};if(WSAPoll(&fd,1,250)!=1)throw std::runtime_error("Arduino localhost connection timed out");
#else
            if(errno!=EINPROGRESS)throw std::runtime_error("Cannot connect Arduino localhost socket");
            pollfd fd{s,POLLOUT,0};if(poll(&fd,1,250)!=1)throw std::runtime_error("Arduino localhost connection timed out");
#endif
            int error=0;LENGTH length=sizeof(error);
            if(getsockopt(s,SOL_SOCKET,SO_ERROR,reinterpret_cast<char*>(&error),&length)||error)throw std::runtime_error("Arduino localhost connection failed");
        }
        NoDelay(s);return s;
    }
    catch(...){Close(s);throw;}
}
// Framed Windows monitor link: uint16 little-endian size, followed by a
// SERIAL/BAUD ArduinoPacket. Bounded buffers also bound a stalled IDE client.
class FRAMED
{
    std::vector<std::uint8_t> m_input,m_output;
    std::size_t m_sent=0;
public:
    void Reset(){m_input.clear();m_output.clear();m_sent=0;}
    bool Queue(const std::vector<std::uint8_t>& packet)
    {
        if(packet.size()<5||packet.size()>4101)throw std::runtime_error("Invalid Arduino monitor packet");
        if(m_sent){m_output.erase(m_output.begin(),m_output.begin()+m_sent);m_sent=0;}
        if(m_output.size()+packet.size()+2>65536)return false;
        m_output.push_back(packet.size()&255);m_output.push_back((packet.size()>>8)&255);
        m_output.insert(m_output.end(),packet.begin(),packet.end());return true;
    }
    void Flush(SOCKET_HANDLE s)
    {
        if(m_output.empty())return;
        const auto sent=Send(s,m_output.data()+m_sent,m_output.size()-m_sent);
        if(sent<0){if(Again())return;throw std::runtime_error("Arduino monitor disconnected");}
        m_sent+=sent;if(m_sent==m_output.size()){m_output.clear();m_sent=0;}
    }
    std::vector<std::uint8_t> Read(SOCKET_HANDLE s)
    {
        auto packet=[&]() -> std::vector<std::uint8_t>
        {
            if(m_input.size()<2)return {};
            const auto count=std::size_t(m_input[0])+(std::size_t(m_input[1])<<8);
            if(count<5||count>4101)throw std::runtime_error("Invalid Arduino monitor frame size");
            if(m_input.size()<count+2)return {};
            std::vector<std::uint8_t> value(m_input.begin()+2,m_input.begin()+2+count);
            m_input.erase(m_input.begin(),m_input.begin()+2+count);return value;
        };
        if(auto value=packet();!value.empty())return value;
        std::array<std::uint8_t,4096> bytes{};const auto count=Receive(s,bytes.data(),bytes.size());
        if(count<0){if(Again())return {};throw std::runtime_error("Arduino monitor read failed");}
        if(!count)throw std::runtime_error("Arduino monitor disconnected");
        m_input.insert(m_input.end(),bytes.begin(),bytes.begin()+count);return packet();
    }
};
}
