/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "arduino_socket.h"
#include "host_bridge_arduino.h"
#include "platform_runtime.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <deque>
#include <fstream>
#include <stdexcept>

namespace CIRCUITALIVE
{
namespace
{
// RFC2217 is understood directly by stock pyserial/esptool on Linux and
// Windows. No privileged USB/COM driver or firmware conversion is involved.
class ESP_SERIAL_BACKEND final : public HOST_BACKEND
{
    using CLOCK=std::chrono::steady_clock;
    ARDUINO_IO::SOCKET_HANDLE m_listener=ARDUINO_IO::INVALID,m_client=ARDUINO_IO::INVALID;
    std::vector<std::uint8_t> m_wire,m_sub,m_data;
    std::size_t m_sent=0;
    std::deque<std::vector<std::uint8_t>> m_events;
    unsigned m_state=0,m_verb=0,m_baud=115200;
    std::uint32_t m_generation=0;
    bool m_paused=false,m_dtr=false,m_rts=false,m_upload=false;
    std::filesystem::path m_registry;
    std::string m_endpoint;
    CLOCK::time_point m_heartbeat{};
    void Queue(const std::vector<std::uint8_t>& bytes)
    {
        if(m_sent){m_wire.erase(m_wire.begin(),m_wire.begin()+m_sent);m_sent=0;}
        if(m_wire.size()+bytes.size()>262144)throw std::runtime_error("ESP serial output queue overflow");
        m_wire.insert(m_wire.end(),bytes.begin(),bytes.end());
    }
    void Event(ARDUINO_PACKET type,const std::vector<std::uint8_t>& bytes={})
    {
        if(m_events.size()>=128)throw std::runtime_error("ESP serial control queue overflow");
        m_events.push_back(ArduinoPacket(type,m_generation,bytes));
    }
    void Disconnect()
    {
        if(m_client==ARDUINO_IO::INVALID)return;
        ARDUINO_IO::Close(m_client);m_client=ARDUINO_IO::INVALID;
        Event(ARDUINO_PACKET::DISCONNECT);m_wire.clear();m_sent=0;m_sub.clear();m_data.clear();m_state=0;
    }
    void Flush()
    {
        if(m_client==ARDUINO_IO::INVALID||m_sent==m_wire.size())return;
        const auto n=ARDUINO_IO::Send(m_client,m_wire.data()+m_sent,m_wire.size()-m_sent);
        if(n<0){if(!ARDUINO_IO::Again())Disconnect();return;}
        m_sent+=n;if(m_sent==m_wire.size()){m_wire.clear();m_sent=0;}
    }
    void Data()
    {if(!m_data.empty()){Event(ARDUINO_PACKET::PROGRAM,m_data);m_data.clear();}}
    void Subnegotiation()
    {
        if(m_sub.size()<2||m_sub[0]!=44)return;
        const unsigned command=m_sub[1];
        auto value=std::vector<std::uint8_t>(m_sub.begin()+2,m_sub.end());
        if(command==1&&value.size()==4)
        {
            unsigned baud=0;for(auto b:value)baud=(baud<<8)|b;
            if(baud>=300&&baud<=4000000){m_baud=baud;std::vector<std::uint8_t> bytes;for(unsigned i=0;i<4;++i)bytes.push_back(baud>>(i*8));Event(ARDUINO_PACKET::BAUD,bytes);}
        }
        if(command==5&&value.size()==1)
        {
            const bool previous=m_rts;
            if(value[0]==8)m_dtr=true;else if(value[0]==9)m_dtr=false;
            else if(value[0]==11)m_rts=true;else if(value[0]==12)m_rts=false;
            if(previous&&!m_rts&&!m_dtr)Event(ARDUINO_PACKET::RESET);
        }
        if(command==0)value={'C','i','r','c','u','i','t','A','l','i','v','e',' ','E','S','P'};
        if(command==6)value={0};
        if(command==7)value={0xb0};
        std::vector<std::uint8_t> reply{255,250,44,std::uint8_t(command+100)};
        for(auto b:value){reply.push_back(b);if(b==255)reply.push_back(b);}
        reply.insert(reply.end(),{255,240});Queue(reply);
    }
    void Input(const std::uint8_t* bytes,std::size_t size)
    {
        for(std::size_t i=0;i<size;++i)
        {
            const auto b=bytes[i];
            switch(m_state)
            {
            case 0:if(b==255)m_state=1;else m_data.push_back(b);break;
            case 1:
                if(b==255){m_data.push_back(b);m_state=0;}
                else
                {
                    Data();
                    if(b==250){m_sub.clear();m_state=3;}
                    else if(b>=251&&b<=254){m_verb=b;m_state=2;}
                    else m_state=0;
                }
                break;
            case 2:
                if(m_verb==251||m_verb==253)
                {
                    const bool supported=b==0||b==3||b==44;
                    Queue({255,std::uint8_t(m_verb==251?(supported?253:254):(supported?251:252)),b});
                }
                m_state=0;break;
            case 3:if(b==255)m_state=4;else m_sub.push_back(b);break;
            case 4:
                if(b==255){m_sub.push_back(b);m_state=3;}
                else {if(b==240)Subnegotiation();m_state=0;}
                break;
            }
            if(m_sub.size()>256)throw std::runtime_error("ESP RFC2217 control frame overflow");
        }
        Data();
    }
public:
    ~ESP_SERIAL_BACKEND() override
    {ARDUINO_IO::Close(m_client);ARDUINO_IO::Close(m_listener);if(!m_registry.empty()){std::error_code e;std::filesystem::remove(m_registry,e);}}
    void Open(const HOST_CONNECTION_CONFIG& config) override
    {
        const auto context=nlohmann::json::parse(config.contextJson);
        const auto& options=context.at("options");
        const auto chip=options.at("espChip").get<std::string>();
        if(chip!="esp8266"&&chip!="esp32")throw std::runtime_error("Invalid ESP programming profile");
        unsigned port=0;m_listener=ARDUINO_IO::Listen(port);
        m_endpoint="rfc2217://127.0.0.1:"+std::to_string(port);
        PrepareArduinoRegistryDirectory();
        m_registry=ArduinoRegistryDirectory()/(std::to_string(ProcessId())+"-esp-"+std::to_string(port)+".json");
        auto staging=m_registry;staging+=".tmp";
        const auto record=nlohmann::json{{"pid",ProcessId()},{"port",{
            {"address",m_endpoint},{"label","CircuitAlive "+chip+" ("+options.value("programmerTarget",config.id)+")"},
            {"protocol","circuitalive-esp"},{"protocolLabel","ESP virtual serial"},
            {"hardwareId","circuitalive:"+std::to_string(ProcessId())+":"+options.value("boardIdentity",config.id)},
            {"properties",{{"chip",chip},{"board",options.value("espBoard",chip=="esp8266"?"esp8266:esp8266:generic":"esp32:esp32:esp32")},
                {"programmer","127.0.0.1:"+std::to_string(port)}}}}}};
        {std::ofstream stream(staging,std::ios::binary);stream<<record.dump();stream.close();if(!stream)throw std::runtime_error("Cannot publish ESP serial port");}
        ReplaceSavedFile(staging,m_registry);m_heartbeat=CLOCK::now();
    }
    void Pause(bool paused) override {m_paused=paused;if(paused)Disconnect();}
    std::string Endpoint() const override {return m_endpoint;}
    std::string State() const override {return "connected";}
    std::optional<std::vector<std::uint8_t>> Read() override
    {
        Flush();
        if(CLOCK::now()-m_heartbeat>std::chrono::seconds(2))
        {std::filesystem::last_write_time(m_registry,std::filesystem::file_time_type::clock::now());m_heartbeat=CLOCK::now();}
        if(m_events.empty())
        {
            const auto incoming=accept(m_listener,nullptr,nullptr);
            if(incoming!=ARDUINO_IO::INVALID)
            {
                if(m_paused||m_client!=ARDUINO_IO::INVALID)ARDUINO_IO::Close(incoming);
                else {m_client=incoming;ARDUINO_IO::Nonblocking(m_client);ARDUINO_IO::NoDelay(m_client);
                    if(!++m_generation)++m_generation;m_dtr=m_rts=m_upload=false;Event(ARDUINO_PACKET::CONNECT);}
            }
        }
        if(m_events.empty()&&m_client!=ARDUINO_IO::INVALID)
        {
            std::array<std::uint8_t,4096> bytes{};const auto n=ARDUINO_IO::Receive(m_client,bytes.data(),bytes.size());
            if(n>0)Input(bytes.data(),n);
            else if(!n||!ARDUINO_IO::Again())Disconnect();
        }
        if(m_events.empty())return {};
        auto packet=std::move(m_events.front());m_events.pop_front();return packet;
    }
    std::optional<std::size_t> Write(const std::uint8_t* bytes,std::size_t size) override
    {
        if(size<5)throw std::runtime_error("Invalid ESP serial packet");
        if(m_client==ARDUINO_IO::INVALID)return size;
        const auto type=static_cast<ARDUINO_PACKET>(bytes[0]);
        if(type==ARDUINO_PACKET::PROGRAM)
        {
            std::uint32_t generation=0;for(unsigned i=0;i<4;++i)generation|=std::uint32_t(bytes[i+1])<<(8*i);
            if(generation!=m_generation)return size;
            m_upload=true;
        }
        else if(type!=ARDUINO_PACKET::SERIAL)throw std::runtime_error("Invalid ESP output packet type");
        else if(m_upload)return size;
        if(m_wire.size()-m_sent+(size-5)*2>262144)return {};
        if(m_sent){m_wire.erase(m_wire.begin(),m_wire.begin()+m_sent);m_sent=0;}
        for(std::size_t i=5;i<size;++i){m_wire.push_back(bytes[i]);if(bytes[i]==255)m_wire.push_back(255);}
        Flush();return size;
    }
};
}
std::unique_ptr<HOST_BACKEND> CreateEspSerialBackend(){return std::make_unique<ESP_SERIAL_BACKEND>();}
}
