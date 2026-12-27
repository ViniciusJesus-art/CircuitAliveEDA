/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "arduino_socket.h"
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
#ifdef _WIN32
class MONITOR_BACKEND final : public HOST_BACKEND
{
    ARDUINO_IO::SOCKET_HANDLE m_listener=ARDUINO_IO::INVALID,m_client=ARDUINO_IO::INVALID;
    ARDUINO_IO::FRAMED m_link;
    unsigned m_baud=9600;
    std::string m_endpoint;
    void Disconnect(){ARDUINO_IO::Close(m_client);m_client=ARDUINO_IO::INVALID;m_link.Reset();}
public:
    ~MONITOR_BACKEND() override {Disconnect();ARDUINO_IO::Close(m_listener);}
    void Open(const HOST_CONNECTION_CONFIG&) override
    {unsigned port=0;m_listener=ARDUINO_IO::Listen(port);m_endpoint="circuitalive:127.0.0.1:"+std::to_string(port);}
    std::string Endpoint() const override {return m_endpoint;}
    std::string State() const override {return "connected";}
    std::optional<unsigned> SerialBaud() const override {return m_baud;}
    std::optional<std::vector<std::uint8_t>> Read() override
    {
        if(m_client!=ARDUINO_IO::INVALID)
        {
            char byte=0;const auto count=recv(m_client,&byte,1,MSG_PEEK);
            if(!count||(count<0&&!ARDUINO_IO::Again()))Disconnect();
        }
        const auto incoming=accept(m_listener,nullptr,nullptr);
        if(incoming!=ARDUINO_IO::INVALID)
        {
            if(m_client!=ARDUINO_IO::INVALID)ARDUINO_IO::Close(incoming);
            else {m_client=incoming;ARDUINO_IO::Nonblocking(m_client);ARDUINO_IO::NoDelay(m_client);}
        }
        if(m_client==ARDUINO_IO::INVALID)return {};
        try
        {
            m_link.Flush(m_client);const auto packet=m_link.Read(m_client);
            if(packet.empty())return {};
            if(std::any_of(packet.begin()+1,packet.begin()+5,[](auto b){return b!=0;}))throw std::runtime_error("Invalid monitor generation");
            if(packet[0]==std::uint8_t(ARDUINO_PACKET::BAUD)&&packet.size()==9)
            {
                unsigned rate=0;for(unsigned i=0;i<4;i++)rate|=unsigned(packet[5+i])<<(8*i);
                if(rate<300||rate>1000000)throw std::runtime_error("Invalid monitor baud rate");
                m_baud=rate;return {};
            }
            if(packet[0]!=std::uint8_t(ARDUINO_PACKET::SERIAL))throw std::runtime_error("Invalid monitor packet type");
            return std::vector<std::uint8_t>(packet.begin()+5,packet.end());
        }
        catch(const std::exception&){Disconnect();return {};}
    }
    std::optional<std::size_t> Write(const std::uint8_t* data,std::size_t count) override
    {
        if(m_client==ARDUINO_IO::INVALID)return count;
        const auto size=std::min<std::size_t>(count,4096);
        try
        {
            m_link.Flush(m_client);
            if(!m_link.Queue(ArduinoPacket(ARDUINO_PACKET::SERIAL,0,{data,data+size})))return {};
            m_link.Flush(m_client);return size;
        }
        catch(const std::exception&){Disconnect();return count;}
    }
};
#endif
class ARDUINO_BACKEND final : public HOST_BACKEND
{
    std::unique_ptr<HOST_BACKEND> m_serial;
    using CLOCK=std::chrono::steady_clock;
    ARDUINO_IO::SOCKET_HANDLE m_listener=ARDUINO_IO::INVALID,m_client=ARDUINO_IO::INVALID;
    std::uint32_t m_generation=0;
    unsigned m_baud=9600;
    bool m_paused=false,m_writeSerial=false;
    std::vector<std::uint8_t> m_pending,m_serialPending;
    std::size_t m_offset=0;
    std::deque<std::vector<std::uint8_t>> m_events;
    std::filesystem::path m_registry;
    CLOCK::time_point m_activity{},m_heartbeat{};
    std::string m_endpoint;
    void Disconnect()
    {
        if(m_client==ARDUINO_IO::INVALID)return;
        ARDUINO_IO::Close(m_client);m_client=ARDUINO_IO::INVALID;
        if(!m_writeSerial){m_pending.clear();m_offset=0;}
        m_events.push_back(ArduinoPacket(ARDUINO_PACKET::DISCONNECT,m_generation));
    }
    void Flush()
    {
        if(m_pending.empty())return;
        std::optional<std::size_t> sent;
        if(m_writeSerial)sent=m_serial->Write(m_pending.data()+m_offset,m_pending.size()-m_offset);
        else if(m_client!=ARDUINO_IO::INVALID)
        {
            const auto count=ARDUINO_IO::Send(m_client,m_pending.data()+m_offset,m_pending.size()-m_offset);
            if(count<0){if(!ARDUINO_IO::Again())Disconnect();return;}sent=count;
        }
        else {m_pending.clear();m_offset=0;return;}
        if(sent){m_offset+=*sent;if(m_offset==m_pending.size()){m_pending.clear();m_offset=0;}}
    }
public:
    explicit ARDUINO_BACKEND(std::unique_ptr<HOST_BACKEND> serial):m_serial(std::move(serial)){}
    ~ARDUINO_BACKEND() override
    {
        ARDUINO_IO::Close(m_client);
        ARDUINO_IO::Close(m_listener);
        if(!m_registry.empty()){std::error_code error;std::filesystem::remove(m_registry,error);}
    }
    void Open(const HOST_CONNECTION_CONFIG& c) override
    {
        const auto context=nlohmann::json::parse(c.contextJson);
        const auto options=context.at("options");
        const auto* board=ArduinoBoard(options.value("arduinoBoard",""));
        if(!board||options.value("programmerTarget","").empty())
            throw std::runtime_error("Invalid Arduino board programmer profile");
        auto serial=c;serial.transport="pty";serial.baud=m_baud=9600;
#ifdef _WIN32
        m_serial=std::make_unique<MONITOR_BACKEND>();
#endif
        m_serial->Open(serial);
        unsigned port=0;m_listener=ARDUINO_IO::Listen(port);
        const auto programmer="127.0.0.1:"+std::to_string(port);
        m_endpoint=m_serial->Endpoint()+"; upload="+programmer;
        const auto directory=ArduinoRegistryDirectory();
        PrepareArduinoRegistryDirectory();
        m_registry=directory/(std::to_string(ProcessId())+"-"+std::to_string(port)+".json");
        auto temporary=m_registry;temporary+=".tmp";
#ifndef _WIN32
        const int output=open(temporary.c_str(),O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);
        if(output<0)throw std::runtime_error("Cannot publish Arduino discovery record");
#endif
        const auto identity=options.value("boardIdentity",c.id);
        const auto record=nlohmann::json{{"pid",ProcessId()},{"port",{
            {"address",m_serial->Endpoint()},{"label","CircuitAlive "+board->name+" ("+c.id+")"},
            {"protocol","serial"},{"protocolLabel","CircuitAlive virtual serial"},
            {"hardwareId","circuitalive:"+std::to_string(ProcessId())+":"+identity},
            {"properties",{{"board","circuitalive_"+board->id},{"programmer",programmer}}}}}}.dump();
#ifdef _WIN32
        {std::ofstream output(temporary,std::ios::binary);output<<record;output.close();if(!output)throw std::runtime_error("Cannot publish Arduino discovery record");}
        ReplaceSavedFile(temporary,m_registry);
#else
        const auto written=write(output,record.data(),record.size());close(output);
        if(written!=static_cast<ssize_t>(record.size())||rename(temporary.c_str(),m_registry.c_str()))
        {unlink(temporary.c_str());throw std::runtime_error("Cannot publish Arduino discovery record");}
#endif
        m_heartbeat=CLOCK::now();
    }
    void Pause(bool paused) override
    {
        m_paused=paused;if(paused)Disconnect();
    }
    std::optional<std::vector<std::uint8_t>> Read() override
    {
        Flush();
        if(CLOCK::now()-m_heartbeat>std::chrono::seconds(2))
        {std::filesystem::last_write_time(m_registry,std::filesystem::file_time_type::clock::now());m_heartbeat=CLOCK::now();}
        if(m_client!=ARDUINO_IO::INVALID&&CLOCK::now()-m_activity>std::chrono::seconds(10))Disconnect();
        // Bound control events as well as byte buffers. A paused simulation
        // refuses uploads; Serial Monitor bytes remain buffered by Host Bridge.
        if(m_events.empty())
        {
            const auto incoming=accept(m_listener,nullptr,nullptr);
            if(incoming!=ARDUINO_IO::INVALID)
            {
                if(m_paused||m_client!=ARDUINO_IO::INVALID)ARDUINO_IO::Close(incoming);
                else
                {
                    m_client=incoming;ARDUINO_IO::Nonblocking(m_client);ARDUINO_IO::NoDelay(m_client);
                    if(!++m_generation)++m_generation;
                    m_activity=CLOCK::now();
                    m_events.push_back(ArduinoPacket(ARDUINO_PACKET::CONNECT,m_generation));
                }
            }
            else if(!ARDUINO_IO::Again())throw std::runtime_error("Arduino programmer accept failed");
        }
        if(!m_events.empty()){auto event=std::move(m_events.front());m_events.pop_front();return event;}
        if(m_client!=ARDUINO_IO::INVALID)
        {
            std::array<std::uint8_t,4096> bytes{};const auto count=ARDUINO_IO::Receive(m_client,bytes.data(),bytes.size());
            if(count>0){m_activity=CLOCK::now();return ArduinoPacket(ARDUINO_PACKET::PROGRAM,m_generation,{bytes.begin(),bytes.begin()+count});}
            if(!count||(count<0&&!ARDUINO_IO::Again()))Disconnect();
        }
        if(m_serialPending.empty())if(auto bytes=m_serial->Read())m_serialPending=std::move(*bytes);
        if(const auto baud=m_serial->SerialBaud();baud&&*baud!=m_baud)
        {
            m_baud=*baud;std::vector<std::uint8_t> bytes;for(unsigned shift=0;shift<32;shift+=8)bytes.push_back((m_baud>>shift)&255);
            return ArduinoPacket(ARDUINO_PACKET::BAUD,0,bytes);
        }
        if(!m_serialPending.empty())
        {
            const auto count=std::min<std::size_t>(4096,m_serialPending.size());
            std::vector<std::uint8_t> bytes(m_serialPending.begin(),m_serialPending.begin()+count);
            m_serialPending.erase(m_serialPending.begin(),m_serialPending.begin()+count);
            return ArduinoPacket(ARDUINO_PACKET::SERIAL,0,bytes);
        }
        return {};
    }
    std::optional<std::size_t> Write(const std::uint8_t* data,std::size_t size) override
    {
        if(size<5||size>65535)throw std::runtime_error("Invalid Arduino bridge packet");
        std::uint32_t generation=0;for(unsigned i=0;i<4;i++)generation|=std::uint32_t(data[i+1])<<(i*8);
        if(data[0]==std::uint8_t(ARDUINO_PACKET::PROGRAM)&&(generation!=m_generation||m_client==ARDUINO_IO::INVALID))return size;
        if(!m_pending.empty())return {};
        if(data[0]!=std::uint8_t(ARDUINO_PACKET::PROGRAM)&&data[0]!=std::uint8_t(ARDUINO_PACKET::SERIAL))
            throw std::runtime_error("Invalid Arduino output packet type");
        m_writeSerial=data[0]==std::uint8_t(ARDUINO_PACKET::SERIAL);
        m_pending.assign(data+5,data+size);m_offset=0;Flush();return size;
    }
    std::string State() const override { return "connected"; }
    std::string Endpoint() const override
    {
        return m_endpoint;
    }
};
}
std::unique_ptr<HOST_BACKEND> CreateArduinoBackend(std::unique_ptr<HOST_BACKEND> serial)
{return std::make_unique<ARDUINO_BACKEND>(std::move(serial));}
}
