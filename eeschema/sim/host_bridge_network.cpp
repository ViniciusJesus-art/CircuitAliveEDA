/* Ethernet frame NAT backend. libslirp is an optional BSD-licensed dependency;
 * the simulation and GUI never call its socket APIs. SPDX-License-Identifier: GPL-3.0-or-later */
#include "host_bridge_network.h"
#include "host_network_policy.h"
#include "../../thirdparty/libslirp/libslirp.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <deque>
#include <limits>
#include <stdexcept>
#ifndef _WIN32
#include <dlfcn.h>
#include <poll.h>
#endif

namespace CIRCUITALIVE
{
namespace
{
using JSON=nlohmann::json;
struct OPTIONS{bool outbound=false,udp=false;in_addr guest{};};
OPTIONS Options(const HOST_CONNECTION_CONFIG& c)
{
    const auto options=JSON::parse(c.contextJson).value("options",JSON::object());OPTIONS out;
    const auto outbound=options.value("outbound",0.);
    const auto protocol=options.value("forwardProtocol",std::string("tcp"));
    const auto guest=options.value("guestIp",std::string("10.0.2.15"));
    if((outbound!=0&&outbound!=1)||(protocol!="tcp"&&protocol!="udp")||inet_pton(AF_INET,guest.c_str(),&out.guest)!=1)
        throw std::runtime_error("Invalid virtual Ethernet network options");
    const auto ip=ntohl(out.guest.s_addr);
    if((ip&0xffffff00)!=0x0a000200||(ip&255)<4||(ip&255)==255)
        throw std::runtime_error("Virtual Ethernet guest address must be 10.0.2.4..254");
    out.outbound=outbound==1;out.udp=protocol=="udp";return out;
}
class SLIRP_API
{
#ifdef _WIN32
    HMODULE library=nullptr;
#else
    void* library=nullptr;
#endif
    template<class T>void Symbol(T& fn,const char* name){
#ifdef _WIN32
        fn=reinterpret_cast<T>(GetProcAddress(library,name));
#else
        fn=reinterpret_cast<T>(dlsym(library,name));
#endif
        if(!fn)throw std::runtime_error("Installed libslirp lacks a required API: "+std::string(name));
    }
public:
    decltype(&slirp_new) create=nullptr;
    decltype(&slirp_cleanup) cleanup=nullptr;
    decltype(&slirp_input) input=nullptr;
    decltype(&slirp_pollfds_fill_socket) fill=nullptr;
    decltype(&slirp_pollfds_poll) poll=nullptr;
    decltype(&slirp_add_hostfwd) forward=nullptr;
    decltype(&slirp_version_string) version=nullptr;
    void Load(){
#ifdef _WIN32
        library=LoadLibraryExW(L"libslirp-0.dll",nullptr,LOAD_LIBRARY_SEARCH_APPLICATION_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
#else
        library=dlopen("libslirp.so.0",RTLD_NOW|RTLD_LOCAL);
#endif
        if(!library)throw std::runtime_error("Virtual Ethernet NAT requires libslirp 4.9 or newer (major version 4)");
        Symbol(version,"slirp_version_string");unsigned major=0,minor=0;
        if(std::sscanf(version(),"%u.%u",&major,&minor)!=2||major!=4||minor<9)
            throw std::runtime_error("Incompatible libslirp: Ethernet NAT requires libslirp >= 4.9 and < 5");
        Symbol(create,"slirp_new");Symbol(cleanup,"slirp_cleanup");Symbol(input,"slirp_input");
        Symbol(fill,"slirp_pollfds_fill_socket");Symbol(poll,"slirp_pollfds_poll");Symbol(forward,"slirp_add_hostfwd");
    }
    ~SLIRP_API(){if(library){
#ifdef _WIN32
        FreeLibrary(library);
#else
        dlclose(library);
#endif
    }}
};
class NAT_BACKEND final:public HOST_BACKEND
{
    struct TIMER{SlirpTimerCb callback;void* opaque;std::int64_t expires=INT64_MAX;};
    SLIRP_API api;Slirp* slirp=nullptr;SlirpCb callbacks{};
    std::vector<std::unique_ptr<TIMER>> timers;
#ifdef _WIN32
    std::vector<WSAPOLLFD> sockets;
#else
    std::vector<pollfd> sockets;
#endif
    std::deque<std::vector<std::uint8_t>> incoming;
    std::size_t bytes=0,capacity=0;std::int64_t now=0;
    std::unique_ptr<HOST_UDP_FORWARD_POLICY> udpPolicy;
    std::string endpoint,error;
    static NAT_BACKEND& Self(void* opaque){return *static_cast<NAT_BACKEND*>(opaque);}
    static slirp_ssize_t Packet(const void* data,std::size_t size,void* opaque) noexcept{
        auto& b=Self(opaque);
        try{
            if(size<14||size>1518||size>b.capacity-b.bytes||b.incoming.size()>=128){b.error="Virtual Ethernet receive queue overflow or oversized frame";return size;}
            const auto* p=static_cast<const std::uint8_t*>(data);if(b.udpPolicy)b.udpPolicy->Observe({p,size},b.now);
            b.incoming.emplace_back(p,p+size);b.bytes+=size;return size;
        }catch(...){return -1;}
    }
    void Pump(){
        std::vector<std::pair<SlirpTimerCb,void*>> due;
        for(auto& t:timers)if(t->expires<=now/1000000){t->expires=INT64_MAX;due.emplace_back(t->callback,t->opaque);}
        for(const auto& [cb,opaque]:due)cb(opaque);
        sockets.clear();std::uint32_t timeout=0;
        api.fill(slirp,&timeout,[](slirp_os_socket fd,int events,void* opaque){auto& b=Self(opaque);short flags=0;
            if(events&SLIRP_POLL_IN)flags|=POLLIN;
            if(events&SLIRP_POLL_OUT)flags|=POLLOUT;
            if(events&SLIRP_POLL_PRI)flags|=POLLPRI;
            if(b.sockets.size()>=256)return -1;
            b.sockets.push_back({fd,flags,0});return int(b.sockets.size()-1);},this);
#ifdef _WIN32
        const auto result=sockets.empty()?0:WSAPoll(sockets.data(),ULONG(sockets.size()),0);
#else
        const auto result=::poll(sockets.data(),sockets.size(),0);
#endif
        api.poll(slirp,result<0,[](int index,void* opaque){auto& b=Self(opaque);if(index<0||std::size_t(index)>=b.sockets.size())return 0;
            const auto events=b.sockets[index].revents;int flags=0;
            if(events&POLLIN)flags|=SLIRP_POLL_IN;
            if(events&POLLOUT)flags|=SLIRP_POLL_OUT;
            if(events&POLLPRI)flags|=SLIRP_POLL_PRI;
            if(events&POLLERR)flags|=SLIRP_POLL_ERR;
            if(events&(POLLHUP|POLLNVAL))flags|=SLIRP_POLL_HUP;
            return flags;},this);
    }
public:
    ~NAT_BACKEND() override{if(slirp)api.cleanup(slirp);}
    void Open(const HOST_CONNECTION_CONFIG& c) override{
        ValidateHostNetwork(c);const auto options=Options(c);capacity=c.queueBytes;api.Load();
        if(options.udp){std::array<std::uint8_t,4> guest{};std::copy_n(reinterpret_cast<const std::uint8_t*>(&options.guest.s_addr),4,guest.begin());
            udpPolicy=std::make_unique<HOST_UDP_FORWARD_POLICY>(guest,c.localPort,options.outbound);}
        callbacks.send_packet=Packet;
        callbacks.guest_error=[](const char* message,void* opaque){Self(opaque).error=std::string(message).substr(0,1024);};
        callbacks.clock_get_ns=[](void* opaque){return Self(opaque).now;};
        callbacks.timer_new=[](SlirpTimerCb cb,void* cbOpaque,void* opaque)->void*{auto& b=Self(opaque);auto t=std::make_unique<TIMER>();t->callback=cb;t->opaque=cbOpaque;
            auto* ptr=t.get();b.timers.push_back(std::move(t));return ptr;};
        callbacks.timer_free=[](void* timer,void* opaque){auto& v=Self(opaque).timers;std::erase_if(v,[&](const auto& t){return t.get()==timer;});};
        callbacks.timer_mod=[](void* timer,std::int64_t expires,void*){static_cast<TIMER*>(timer)->expires=expires;};
        callbacks.notify=[](void*){};
        callbacks.register_poll_socket=[](slirp_os_socket,void*){};
        callbacks.unregister_poll_socket=[](slirp_os_socket,void*){};
        SlirpConfig config{};config.version=6;config.restricted=!options.outbound&&!options.udp;config.in_enabled=true;
        inet_pton(AF_INET,"10.0.2.0",&config.vnetwork);inet_pton(AF_INET,"255.255.255.0",&config.vnetmask);
        inet_pton(AF_INET,"10.0.2.2",&config.vhost);inet_pton(AF_INET,"10.0.2.3",&config.vnameserver);
        config.vdhcp_start=options.guest;config.if_mtu=config.if_mru=1500;config.disable_host_loopback=!options.udp;config.disable_dns=!options.outbound;
        // IPv6, exec helpers, guest forwarding, TFTP and filesystem services
        // are deliberately absent. Restricted mode permits approved hostfwd replies.
        slirp=api.create(&config,&callbacks,this);if(!slirp)throw std::runtime_error("Cannot create virtual Ethernet network");
        in_addr host{};inet_pton(AF_INET,c.address.c_str(),&host);
        if(api.forward(slirp,options.udp,host,c.port,options.guest,c.localPort))throw std::runtime_error("Cannot open approved Ethernet forwarding port");
        const auto guest=JSON::parse(c.contextJson).value("options",JSON::object()).value("guestIp",std::string("10.0.2.15"));
        endpoint=(options.udp?"udp://":"tcp://")+c.address+":"+std::to_string(c.port)+" -> "+guest+":"+std::to_string(c.localPort);
    }
    void Synchronize(double time) override{if(std::isfinite(time)&&time>=0)now=std::int64_t(std::min(time,9e9)*1e9);}
    std::optional<std::vector<std::uint8_t>> Read() override{Pump();if(incoming.empty())return {};
        auto data=std::move(incoming.front());incoming.pop_front();bytes-=data.size();return data;}
    std::optional<std::size_t> Write(const std::uint8_t* data,std::size_t size) override{
        if(size<14||size>1518)throw std::runtime_error("Invalid host Ethernet frame size");
        if(!udpPolicy||udpPolicy->Allows({data,size},now))api.input(slirp,data,int(size));
        return size;}
    std::string State() const override{return "connected";}
    std::string Endpoint() const override{return endpoint;}
    std::string LastError() const override{return error;}
};
}
void ValidateHostNetwork(const HOST_CONNECTION_CONFIG& c)
{
    if(c.address!="127.0.0.1"||!c.port||!c.localPort||c.queueBytes<1536)
        throw std::runtime_error("Virtual Ethernet NAT requires localhost, explicit host/guest ports, and at least 1536 queue bytes");
    Options(c);
}
std::unique_ptr<HOST_BACKEND> CreateNatBackend(){return std::make_unique<NAT_BACKEND>();}
}
