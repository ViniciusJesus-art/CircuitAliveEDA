/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "arduino_socket.h"
#include "host_bridge_gdb.h"
#include <deque>

namespace CIRCUITALIVE
{
std::vector<std::uint8_t> GdbPacket(GDB_EVENT type,std::uint32_t generation,const std::vector<std::uint8_t>& data)
{
    std::vector<std::uint8_t> packet{static_cast<std::uint8_t>(type)};
    for(unsigned i=0;i<4;++i)packet.push_back((generation>>(8*i))&255);
    packet.insert(packet.end(),data.begin(),data.end());return packet;
}
namespace
{
// Reuse the loopback socket helpers shared by upload/monitor transports. All
// socket ownership stays on the Host Bridge I/O thread, including on Windows.
class GDB_BACKEND final : public HOST_BACKEND
{
    ARDUINO_IO::SOCKET_HANDLE m_listener=ARDUINO_IO::INVALID,m_client=ARDUINO_IO::INVALID;
    std::uint32_t m_generation=0;
    std::string m_endpoint;
    std::deque<std::vector<std::uint8_t>> m_events;
    void Disconnect()
    {
        if(m_client==ARDUINO_IO::INVALID)return;
        ARDUINO_IO::Close(m_client);m_client=ARDUINO_IO::INVALID;
        m_pending.clear();m_sent=0;
        m_events.push_back(GdbPacket(GDB_EVENT::DISCONNECT,m_generation));
    }
public:
    ~GDB_BACKEND() override {ARDUINO_IO::Close(m_client);ARDUINO_IO::Close(m_listener);}
    void Open(const HOST_CONNECTION_CONFIG& config) override
    {
        unsigned port=config.port;m_listener=ARDUINO_IO::Listen(port);
        m_endpoint="127.0.0.1:"+std::to_string(port);
    }
    std::string State() const override {return m_client==ARDUINO_IO::INVALID?"listening":"connected";}
    std::string Endpoint() const override {return m_endpoint;}
    std::optional<std::vector<std::uint8_t>> Read() override
    {
        if(!m_events.empty()){auto event=std::move(m_events.front());m_events.pop_front();return event;}
        const auto incoming=accept(m_listener,nullptr,nullptr);
        if(incoming!=ARDUINO_IO::INVALID)
        {
            if(m_client!=ARDUINO_IO::INVALID)ARDUINO_IO::Close(incoming);
            else
            {
                m_client=incoming;
                try {ARDUINO_IO::Nonblocking(m_client);ARDUINO_IO::NoDelay(m_client);}
                catch(...){ARDUINO_IO::Close(m_client);m_client=ARDUINO_IO::INVALID;throw;}
                if(!++m_generation)++m_generation;
                return GdbPacket(GDB_EVENT::CONNECT,m_generation);
            }
        }
        else if(!ARDUINO_IO::Again())throw std::runtime_error("GDB listener accept failed");
        if(m_client!=ARDUINO_IO::INVALID)
        {
            std::array<std::uint8_t,4096> bytes{};
            const auto count=ARDUINO_IO::Receive(m_client,bytes.data(),bytes.size());
            if(count>0)return GdbPacket(GDB_EVENT::DATA,m_generation,{bytes.begin(),bytes.begin()+count});
            if(!count||(count<0&&!ARDUINO_IO::Again()))Disconnect();
        }
        return {};
    }
    std::optional<std::size_t> Write(const std::uint8_t* data,std::size_t size) override
    {
        if(size<5||data[0]!=static_cast<std::uint8_t>(GDB_EVENT::DATA))throw std::runtime_error("Invalid GDB bridge response");
        std::uint32_t generation=0;for(unsigned i=0;i<4;++i)generation|=std::uint32_t(data[i+1])<<(8*i);
        if(generation!=m_generation||m_client==ARDUINO_IO::INVALID)return size;
        // Host Bridge packet writes are atomic at this layer. Keep a bounded
        // unsent tail here rather than exposing the internal header to TCP.
        if(m_pending.empty())m_pending.assign(data+5,data+size);
        const auto sent=ARDUINO_IO::Send(m_client,m_pending.data()+m_sent,m_pending.size()-m_sent);
        if(sent<0){if(ARDUINO_IO::Again())return {};Disconnect();m_pending.clear();m_sent=0;return size;}
        if(!sent){Disconnect();m_pending.clear();m_sent=0;return size;}
        m_sent+=sent;if(m_sent<m_pending.size())return {};
        m_pending.clear();m_sent=0;return size;
    }
private:
    std::vector<std::uint8_t> m_pending;
    std::size_t m_sent=0;
};
}
std::unique_ptr<HOST_BACKEND> CreateGdbBackend(){return std::make_unique<GDB_BACKEND>();}
}
