/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "host_bridge_arduino.h"
#include "arduino_board.h"
#include "platform_runtime.h"
#include <nlohmann/json.hpp>
#include <array>
#include <chrono>
#include <deque>
#include <fstream>
#include <stdexcept>
#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <unistd.h>
#endif

namespace CIRCUITALIVE
{
namespace
{
class ARDUINO_BACKEND final : public HOST_BACKEND
{
    std::unique_ptr<HOST_BACKEND> m_serial;
#ifndef _WIN32
    using CLOCK=std::chrono::steady_clock;
    int m_listener=-1,m_client=-1;
    std::uint32_t m_generation=0;
    unsigned m_baud=9600;
    bool m_paused=false,m_writeSerial=false;
    std::vector<std::uint8_t> m_pending,m_serialPending;
    std::size_t m_offset=0;
    std::deque<std::vector<std::uint8_t>> m_events;
    std::filesystem::path m_registry;
    CLOCK::time_point m_activity{},m_heartbeat{};
    std::string m_endpoint;
    static bool Again(){return errno==EAGAIN||errno==EWOULDBLOCK||errno==EINTR;}
    static void Nonblocking(int fd)
    {
        if(fcntl(fd,F_SETFL,fcntl(fd,F_GETFL)|O_NONBLOCK)<0||fcntl(fd,F_SETFD,FD_CLOEXEC)<0)
            throw std::runtime_error("Cannot configure Arduino upload socket");
    }
    void Disconnect()
    {
        if(m_client<0)return;
        close(m_client);m_client=-1;
        if(!m_writeSerial){m_pending.clear();m_offset=0;}
        m_events.push_back(ArduinoPacket(ARDUINO_PACKET::DISCONNECT,m_generation));
    }
    void Flush()
    {
        if(m_pending.empty())return;
        std::optional<std::size_t> sent;
        if(m_writeSerial)sent=m_serial->Write(m_pending.data()+m_offset,m_pending.size()-m_offset);
        else if(m_client>=0)
        {
            const auto count=send(m_client,m_pending.data()+m_offset,m_pending.size()-m_offset,MSG_NOSIGNAL);
            if(count<0){if(!Again())Disconnect();return;}sent=count;
        }
        else {m_pending.clear();m_offset=0;return;}
        if(sent){m_offset+=*sent;if(m_offset==m_pending.size()){m_pending.clear();m_offset=0;}}
    }
#endif
public:
    explicit ARDUINO_BACKEND(std::unique_ptr<HOST_BACKEND> serial):m_serial(std::move(serial)){}
    ~ARDUINO_BACKEND() override
    {
#ifndef _WIN32
        if(m_client>=0)close(m_client);
        if(m_listener>=0)close(m_listener);
        if(!m_registry.empty()){std::error_code error;std::filesystem::remove(m_registry,error);}
#endif
    }
    void Open(const HOST_CONNECTION_CONFIG& c) override
    {
#ifdef _WIN32
        throw std::runtime_error("Arduino IDE board upload currently requires the Linux PTY backend");
#else
        const auto context=nlohmann::json::parse(c.contextJson);
        const auto options=context.at("options");
        const auto* board=ArduinoBoard(options.value("arduinoBoard",""));
        if(!board||options.value("programmerTarget","").empty())
            throw std::runtime_error("Invalid Arduino board programmer profile");
        auto serial=c;serial.transport="pty";serial.baud=m_baud=9600;m_serial->Open(serial);
        m_listener=socket(AF_INET,SOCK_STREAM,0);
        if(m_listener<0)throw std::runtime_error("Cannot create Arduino programmer listener");
        Nonblocking(m_listener);
        sockaddr_in address{};address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        if(bind(m_listener,reinterpret_cast<sockaddr*>(&address),sizeof(address))||listen(m_listener,1))
            throw std::runtime_error("Cannot bind Arduino programmer to localhost");
        socklen_t size=sizeof(address);
        if(getsockname(m_listener,reinterpret_cast<sockaddr*>(&address),&size))throw std::runtime_error("Cannot obtain Arduino upload port");
        const auto programmer="127.0.0.1:"+std::to_string(ntohs(address.sin_port));
        m_endpoint=m_serial->Endpoint()+"; upload="+programmer;
        const auto directory=ArduinoRegistryDirectory();
        if(mkdir(directory.c_str(),0700)&&errno!=EEXIST)throw std::runtime_error("Cannot create Arduino discovery directory");
        struct stat info{};
        if(lstat(directory.c_str(),&info)||!S_ISDIR(info.st_mode)||info.st_uid!=getuid()||(info.st_mode&077))
            throw std::runtime_error("Arduino discovery directory must be private to the current user");
        m_registry=directory/(std::to_string(ProcessId())+"-"+std::to_string(ntohs(address.sin_port))+".json");
        const auto temporary=m_registry.string()+".tmp";
        const int output=open(temporary.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);
        if(output<0)throw std::runtime_error("Cannot publish Arduino discovery record");
        const auto identity=options.value("boardIdentity",c.id);
        const auto record=nlohmann::json{{"pid",ProcessId()},{"port",{
            {"address",m_serial->Endpoint()},{"label","CircuitAlive "+board->name+" ("+c.id+")"},
            {"protocol","serial"},{"protocolLabel","CircuitAlive virtual serial"},
            {"hardwareId","circuitalive:"+std::to_string(ProcessId())+":"+identity},
            {"properties",{{"board","circuitalive_"+board->id},{"programmer",programmer}}}}}}.dump();
        const auto written=write(output,record.data(),record.size());close(output);
        if(written!=static_cast<ssize_t>(record.size())||rename(temporary.c_str(),m_registry.c_str()))
        {unlink(temporary.c_str());throw std::runtime_error("Cannot publish Arduino discovery record");}
        m_heartbeat=CLOCK::now();
#endif
    }
    void Pause(bool paused) override
    {
#ifndef _WIN32
        m_paused=paused;if(paused)Disconnect();
#endif
    }
    std::optional<std::vector<std::uint8_t>> Read() override
    {
#ifdef _WIN32
        return {};
#else
        Flush();
        if(CLOCK::now()-m_heartbeat>std::chrono::seconds(2))
        {std::filesystem::last_write_time(m_registry,std::filesystem::file_time_type::clock::now());m_heartbeat=CLOCK::now();}
        if(m_client>=0&&CLOCK::now()-m_activity>std::chrono::seconds(10))Disconnect();
        // Bound control events as well as byte buffers. A paused simulation
        // refuses uploads; Serial Monitor bytes remain buffered by Host Bridge.
        if(m_events.empty())
        {
            const int incoming=accept(m_listener,nullptr,nullptr);
            if(incoming>=0)
            {
                if(m_paused||m_client>=0)close(incoming);
                else
                {
                    m_client=incoming;Nonblocking(m_client);const int one=1;
                    setsockopt(m_client,IPPROTO_TCP,TCP_NODELAY,&one,sizeof(one));
                    if(!++m_generation)++m_generation;
                    m_activity=CLOCK::now();
                    m_events.push_back(ArduinoPacket(ARDUINO_PACKET::CONNECT,m_generation));
                }
            }
            else if(!Again())throw std::runtime_error("Arduino programmer accept failed");
        }
        if(!m_events.empty()){auto event=std::move(m_events.front());m_events.pop_front();return event;}
        if(m_client>=0)
        {
            std::array<std::uint8_t,4096> bytes{};const auto count=recv(m_client,bytes.data(),bytes.size(),0);
            if(count>0){m_activity=CLOCK::now();return ArduinoPacket(ARDUINO_PACKET::PROGRAM,m_generation,{bytes.begin(),bytes.begin()+count});}
            if(!count||(count<0&&!Again()))Disconnect();
        }
        if(const auto baud=m_serial->SerialBaud();baud&&*baud!=m_baud)
        {
            m_baud=*baud;std::vector<std::uint8_t> bytes;for(unsigned shift=0;shift<32;shift+=8)bytes.push_back((m_baud>>shift)&255);
            return ArduinoPacket(ARDUINO_PACKET::BAUD,0,bytes);
        }
        if(m_serialPending.empty())if(auto bytes=m_serial->Read())m_serialPending=std::move(*bytes);
        if(!m_serialPending.empty())
        {
            const auto count=std::min<std::size_t>(4096,m_serialPending.size());
            std::vector<std::uint8_t> bytes(m_serialPending.begin(),m_serialPending.begin()+count);
            m_serialPending.erase(m_serialPending.begin(),m_serialPending.begin()+count);
            return ArduinoPacket(ARDUINO_PACKET::SERIAL,0,bytes);
        }
        return {};
#endif
    }
    std::optional<std::size_t> Write(const std::uint8_t* data,std::size_t size) override
    {
#ifdef _WIN32
        return {};
#else
        if(size<5||size>65535)throw std::runtime_error("Invalid Arduino bridge packet");
        std::uint32_t generation=0;for(unsigned i=0;i<4;i++)generation|=std::uint32_t(data[i+1])<<(i*8);
        if(data[0]==std::uint8_t(ARDUINO_PACKET::PROGRAM)&&(generation!=m_generation||m_client<0))return size;
        if(!m_pending.empty())return {};
        if(data[0]!=std::uint8_t(ARDUINO_PACKET::PROGRAM)&&data[0]!=std::uint8_t(ARDUINO_PACKET::SERIAL))
            throw std::runtime_error("Invalid Arduino output packet type");
        m_writeSerial=data[0]==std::uint8_t(ARDUINO_PACKET::SERIAL);
        m_pending.assign(data+5,data+size);m_offset=0;Flush();return size;
#endif
    }
    std::string State() const override { return "connected"; }
    std::string Endpoint() const override
    {
#ifdef _WIN32
        return {};
#else
        return m_endpoint;
#endif
    }
};
}
std::unique_ptr<HOST_BACKEND> CreateArduinoBackend(std::unique_ptr<HOST_BACKEND> serial)
{return std::make_unique<ARDUINO_BACKEND>(std::move(serial));}
}
