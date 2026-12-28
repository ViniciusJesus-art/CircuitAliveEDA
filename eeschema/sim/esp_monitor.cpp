/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "arduino_socket.h"
#include "esp_monitor.h"
#include <nlohmann/json.hpp>
#include <atomic>
#include <array>
#include <deque>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>

namespace CIRCUITALIVE
{
namespace
{
using JSON=nlohmann::json;
const std::map<std::string,unsigned> RATES={{"300",300},{"1200",1200},{"2400",2400},{"4800",4800},
    {"9600",9600},{"19200",19200},{"38400",38400},{"57600",57600},{"115200",115200},
    {"230400",230400},{"460800",460800},{"921600",921600},{"1000000",1000000}};
class MONITOR
{
    ARDUINO_IO::SOCKET_HANDLE m_board=ARDUINO_IO::INVALID,m_client=ARDUINO_IO::INVALID;
    std::atomic<bool> m_stop{false};std::thread m_thread;std::mutex m_mutex;
    std::deque<std::uint8_t> m_boardOutput;
    std::function<void(const JSON&)> m_emit;
public:
    explicit MONITOR(std::function<void(const JSON&)> emit):m_emit(std::move(emit)){}
    ~MONITOR(){Close();}
    void Configure(const std::string& baud)
    {
        if(m_board==ARDUINO_IO::INVALID)return;
        const auto rate=RATES.at(baud);std::lock_guard lock(m_mutex);
        m_boardOutput.insert(m_boardOutput.end(),{255,250,44,1});
        for(int shift=24;shift>=0;shift-=8){auto b=std::uint8_t(rate>>shift);m_boardOutput.push_back(b);if(b==255)m_boardOutput.push_back(b);}
        m_boardOutput.insert(m_boardOutput.end(),{255,240});
    }
    void Close()
    {
        m_stop=true;if(m_thread.joinable())m_thread.join();
        ARDUINO_IO::Close(m_board);ARDUINO_IO::Close(m_client);m_board=m_client=ARDUINO_IO::INVALID;
        m_boardOutput.clear();
    }
    void Open(const std::string& endpoint,const std::string& port,const std::string& baud)
    {
        Close();
        if(!port.starts_with("rfc2217://127.0.0.1:"))throw std::runtime_error("Unknown ESP serial address");
        try
        {
            m_board=ARDUINO_IO::Connect(port.substr(10));m_client=ARDUINO_IO::Connect(endpoint);
            m_boardOutput={255,251,0,255,253,0,255,253,44};Configure(baud);
            m_stop=false;m_thread=std::thread([this]{Run();});
        }
        catch(...){Close();throw;}
    }
private:
    void Run()
    {
        std::deque<std::uint8_t> clientOutput;std::array<std::uint8_t,4096> bytes{};unsigned state=0;
        try
        {
            while(!m_stop)
            {
                if(clientOutput.size()<65536)
                {
                    const auto count=ARDUINO_IO::Receive(m_board,bytes.data(),std::min(bytes.size(),65536-clientOutput.size()));
                    if(!count||(count<0&&!ARDUINO_IO::Again()))throw std::runtime_error("ESP serial port disconnected");
                    for(int i=0;i<count;++i)
                    {
                        const auto b=bytes[i];
                        if(!state){if(b==255)state=1;else clientOutput.push_back(b);}
                        else if(state==1){if(b==255){clientOutput.push_back(b);state=0;}else if(b==250)state=3;else if(b>=251&&b<=254)state=2;else state=0;}
                        else if(state==2)state=0;
                        else if(state==3){if(b==255)state=4;}
                        else state=b==255?3:0;
                    }
                }
                {
                    std::lock_guard lock(m_mutex);
                    if(m_boardOutput.size()<=65534)
                    {
                        const auto count=ARDUINO_IO::Receive(m_client,bytes.data(),std::min(bytes.size(),(65536-m_boardOutput.size())/2));
                        if(!count||(count<0&&!ARDUINO_IO::Again()))throw std::runtime_error("IDE serial monitor disconnected");
                        for(int i=0;i<count;++i){m_boardOutput.push_back(bytes[i]);if(bytes[i]==255)m_boardOutput.push_back(255);}
                    }
                    if(!m_boardOutput.empty())
                    {
                        const auto size=std::min(bytes.size(),m_boardOutput.size());std::copy_n(m_boardOutput.begin(),size,bytes.begin());
                        const auto count=ARDUINO_IO::Send(m_board,bytes.data(),size);
                        if(count<0&&!ARDUINO_IO::Again())throw std::runtime_error("Cannot write ESP serial monitor data");
                        for(int i=0;i<count;++i)m_boardOutput.pop_front();
                    }
                }
                if(!clientOutput.empty())
                {
                    const auto size=std::min(bytes.size(),clientOutput.size());std::copy_n(clientOutput.begin(),size,bytes.begin());
                    const auto count=ARDUINO_IO::Send(m_client,bytes.data(),size);
                    if(count<0&&!ARDUINO_IO::Again())throw std::runtime_error("Cannot write IDE monitor data");
                    for(int i=0;i<count;++i)clientOutput.pop_front();
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
        catch(const std::exception& error){if(!m_stop)m_emit({{"eventType","port_closed"},{"message",error.what()}});}
    }
};
}
int RunEspMonitor(const std::function<bool(const std::string&)>& validPort)
{
    std::mutex output;auto emit=[&](const JSON& value){std::lock_guard lock(output);std::cout<<value.dump()<<std::endl;};
    MONITOR monitor(emit);std::string baud="115200",line;bool hello=false;
    while(std::getline(std::cin,line))
    {
        std::istringstream words(line);std::string command,a,b;words>>command>>a>>b;
        const std::map<std::string,std::string> events={{"HELLO","hello"},{"DESCRIBE","describe"},{"CONFIGURE","configure"},{"OPEN","open"},{"CLOSE","close"},{"QUIT","quit"}};
        const auto event=events.contains(command)?events.at(command):"command_error";
        try
        {
            if(command=="HELLO"){hello=true;emit({{"eventType",event},{"protocolVersion",1},{"message","OK"}});continue;}
            if(!hello)throw std::runtime_error("HELLO must be the first command");
            if(command=="DESCRIBE")
            {
                JSON rates=JSON::array();for(const auto& [rate,value]:RATES)rates.push_back(rate);
                emit({{"eventType",event},{"message","OK"},{"port_description",{{"protocol","circuitalive-esp"},
                    {"configuration_parameters",{{"baudrate",{{"label","Baud rate"},{"type","enum"},{"value",rates},{"selected",baud}}}}}}}});continue;
            }
            if(command=="CONFIGURE")
            {if(a!="baudrate"||!RATES.contains(b))throw std::runtime_error("Unsupported ESP monitor setting");monitor.Configure(b);baud=b;}
            else if(command=="OPEN")
            {if(!validPort(b))throw std::runtime_error("ESP is offline. Start its CircuitAlive simulation.");monitor.Open(a,b,baud);}
            else if(command=="CLOSE"||command=="QUIT")monitor.Close();
            else throw std::runtime_error("Unknown monitor command");
            emit({{"eventType",event},{"message","OK"}});if(command=="QUIT")break;
        }
        catch(const std::exception& error){emit({{"eventType",event},{"error",true},{"message",error.what()}});}
    }
    return 0;
}
}
