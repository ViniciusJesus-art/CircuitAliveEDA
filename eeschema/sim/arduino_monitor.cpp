/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "arduino_socket.h"
#include "arduino_monitor.h"
#include "host_bridge_arduino.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <deque>
#include <iostream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>
#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace CIRCUITALIVE
{
namespace
{
using JSON=nlohmann::json;
#ifndef _WIN32
const std::map<std::string,speed_t> RATES={{"300",B300},{"600",B600},{"1200",B1200},{"2400",B2400},
    {"4800",B4800},{"9600",B9600},{"19200",B19200},{"38400",B38400},{"57600",B57600},
    {"115200",B115200},{"230400",B230400},{"460800",B460800},{"500000",B500000},
    {"576000",B576000},{"921600",B921600},{"1000000",B1000000}};

class MONITOR
{
    int m_serial=-1,m_socket=-1;
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
    std::function<void(const JSON&)> m_emit;
    static bool Again(){return errno==EAGAIN||errno==EWOULDBLOCK||errno==EINTR;}
    static void Nonblocking(int fd)
    {
        if(fcntl(fd,F_SETFL,fcntl(fd,F_GETFL)|O_NONBLOCK)<0||fcntl(fd,F_SETFD,FD_CLOEXEC)<0)
            throw std::runtime_error("Cannot configure virtual monitor descriptor");
    }
public:
    explicit MONITOR(std::function<void(const JSON&)> emit):m_emit(std::move(emit)){}
    ~MONITOR(){Close();}
    void Configure(const std::string& baud)
    {
        if(m_serial<0)return;
        termios settings{};if(tcgetattr(m_serial,&settings))throw std::runtime_error("Cannot read PTY configuration");
        cfmakeraw(&settings);settings.c_cflag=(settings.c_cflag&~(CSIZE|PARENB|PARODD|CSTOPB))|CS8|CLOCAL|CREAD;
        settings.c_cc[VMIN]=settings.c_cc[VTIME]=0;
        cfsetispeed(&settings,RATES.at(baud));cfsetospeed(&settings,RATES.at(baud));
        if(tcsetattr(m_serial,TCSANOW,&settings))throw std::runtime_error("Cannot configure virtual serial baud rate");
    }
    void Close()
    {
        m_stop=true;
        if(m_socket>=0)shutdown(m_socket,SHUT_RDWR);
        if(m_thread.joinable())m_thread.join();
        if(m_socket>=0)close(m_socket);
        if(m_serial>=0)close(m_serial);
        m_socket=m_serial=-1;
    }
    void Open(const std::string& endpoint,const std::string& port,const std::string& baud)
    {
        Close();
        if(!endpoint.starts_with("127.0.0.1:"))throw std::runtime_error("Monitor client must use IPv4 localhost");
        std::size_t used=0;const auto number=std::stoul(endpoint.substr(10),&used);
        if(!number||number>65535||used!=endpoint.size()-10)throw std::runtime_error("Invalid monitor client port");
        try
        {
            m_serial=open(port.c_str(),O_RDWR|O_NOCTTY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW);
            if(m_serial<0)throw std::runtime_error("Virtual serial port is unavailable");
            Configure(baud);
            m_socket=socket(AF_INET,SOCK_STREAM,0);if(m_socket<0)throw std::runtime_error("Cannot create monitor client connection");
            Nonblocking(m_socket);sockaddr_in address{};address.sin_family=AF_INET;
            address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);address.sin_port=htons(number);
            if(connect(m_socket,reinterpret_cast<sockaddr*>(&address),sizeof(address)))
            {
                if(errno!=EINPROGRESS)throw std::runtime_error("Cannot connect to the IDE monitor client");
                pollfd ready{m_socket,POLLOUT,0};
                if(poll(&ready,1,250)!=1)throw std::runtime_error("IDE monitor client did not accept the connection");
                int error=0;socklen_t length=sizeof(error);
                if(getsockopt(m_socket,SOL_SOCKET,SO_ERROR,&error,&length)||error)throw std::runtime_error("IDE monitor connection failed");
            }
            const int one=1;setsockopt(m_socket,IPPROTO_TCP,TCP_NODELAY,&one,sizeof(one));
            m_stop=false;m_thread=std::thread([this]{Run();});
        }
        catch(...){Close();throw;}
    }
private:
    void Run()
    {
        std::deque<std::uint8_t> toSerial,toClient;std::array<std::uint8_t,4096> bytes{};
        try
        {
            while(!m_stop)
            {
                pollfd descriptors[]={{m_serial,short((toClient.size()<65536?POLLIN:0)|(!toSerial.empty()?POLLOUT:0)),0},
                    {m_socket,short((toSerial.size()<65536?POLLIN:0)|(!toClient.empty()?POLLOUT:0)),0}};
                const int count=poll(descriptors,2,20);if(count<0){if(Again())continue;throw std::runtime_error("Virtual monitor poll failed");}
                for(unsigned i=0;i<2;i++)
                {
                    const auto& descriptor=descriptors[i];
                    if(descriptor.revents&(POLLERR|POLLHUP|POLLNVAL))throw std::runtime_error("Virtual serial port or IDE client disconnected");
                    if(descriptor.revents&POLLIN)
                    {
                        auto& queue=i==0?toClient:toSerial;const auto capacity=std::min(bytes.size(),65536-queue.size());
                        const auto read=i==0?::read(m_serial,bytes.data(),capacity):recv(m_socket,bytes.data(),capacity,0);
                        if(read<0){if(!Again())throw std::runtime_error("Virtual monitor read failed");}
                        else if(!read&&i==1)throw std::runtime_error("IDE monitor client disconnected");
                        else if(read>0)queue.insert(queue.end(),bytes.begin(),bytes.begin()+read);
                    }
                    if(descriptor.revents&POLLOUT)
                    {
                        auto& queue=i==0?toSerial:toClient;const auto length=std::min(bytes.size(),queue.size());
                        std::copy_n(queue.begin(),length,bytes.begin());
                        const auto sent=i==0?::write(m_serial,bytes.data(),length):send(m_socket,bytes.data(),length,MSG_NOSIGNAL);
                        if(sent<0){if(!Again())throw std::runtime_error("Virtual monitor write failed");}
                        else for(ssize_t n=0;n<sent;n++)queue.pop_front();
                    }
                }
            }
        }
        catch(const std::exception& error)
        {if(!m_stop)m_emit({{"eventType","port_closed"},{"message",error.what()}});}
    }
};
#else
const std::map<std::string,unsigned> RATES={{"300",300},{"600",600},{"1200",1200},{"2400",2400},
    {"4800",4800},{"9600",9600},{"19200",19200},{"38400",38400},{"57600",57600},
    {"115200",115200},{"230400",230400},{"460800",460800},{"500000",500000},
    {"576000",576000},{"921600",921600},{"1000000",1000000}};
class MONITOR
{
    ARDUINO_IO::SOCKET_HANDLE m_board=ARDUINO_IO::INVALID,m_client=ARDUINO_IO::INVALID;
    ARDUINO_IO::FRAMED m_link;
    std::mutex m_mutex;
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
    std::function<void(const JSON&)> m_emit;
public:
    explicit MONITOR(std::function<void(const JSON&)> emit):m_emit(std::move(emit)){}
    ~MONITOR(){Close();}
    void Configure(const std::string& baud)
    {
        std::lock_guard lock(m_mutex);
        if(m_board==ARDUINO_IO::INVALID)return;
        const auto rate=RATES.at(baud);std::vector<std::uint8_t> bytes;
        for(unsigned i=0;i<4;i++)bytes.push_back((rate>>(8*i))&255);
        if(!m_link.Queue(ArduinoPacket(ARDUINO_PACKET::BAUD,0,bytes)))throw std::runtime_error("Arduino monitor configuration queue is full");
    }
    void Close()
    {
        m_stop=true;if(m_thread.joinable())m_thread.join();
        ARDUINO_IO::Close(m_board);ARDUINO_IO::Close(m_client);
        m_board=m_client=ARDUINO_IO::INVALID;m_link.Reset();
    }
    void Open(const std::string& endpoint,const std::string& port,const std::string& baud)
    {
        Close();
        if(!port.starts_with("circuitalive:"))throw std::runtime_error("Invalid CircuitAlive monitor port");
        try
        {
            m_board=ARDUINO_IO::Connect(port.substr(13));Configure(baud);
            m_client=ARDUINO_IO::Connect(endpoint);
            m_stop=false;m_thread=std::thread([this]{Run();});
        }
        catch(...){Close();throw;}
    }
private:
    void Run()
    {
        std::vector<std::uint8_t> toBoard,toClient;std::array<std::uint8_t,4096> bytes{};
        try
        {
            while(!m_stop)
            {
                {
                    std::lock_guard lock(m_mutex);m_link.Flush(m_board);
                    if(!toBoard.empty()&&m_link.Queue(ArduinoPacket(ARDUINO_PACKET::SERIAL,0,toBoard)))toBoard.clear();
                    if(toClient.size()<61440)
                    {
                        const auto packet=m_link.Read(m_board);
                        if(!packet.empty())
                        {
                            if(packet[0]!=std::uint8_t(ARDUINO_PACKET::SERIAL))throw std::runtime_error("Invalid virtual monitor response");
                            toClient.insert(toClient.end(),packet.begin()+5,packet.end());
                        }
                    }
                }
                if(toBoard.empty())
                {
                    const auto count=ARDUINO_IO::Receive(m_client,bytes.data(),bytes.size());
                    if(!count||(count<0&&!ARDUINO_IO::Again()))throw std::runtime_error("IDE monitor client disconnected");
                    if(count>0)toBoard.assign(bytes.begin(),bytes.begin()+count);
                }
                if(!toClient.empty())
                {
                    const auto count=ARDUINO_IO::Send(m_client,toClient.data(),toClient.size());
                    if(count<0){if(!ARDUINO_IO::Again())throw std::runtime_error("IDE monitor client disconnected");}
                    else toClient.erase(toClient.begin(),toClient.begin()+count);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        }
        catch(const std::exception& error)
        {if(!m_stop)m_emit({{"eventType","port_closed"},{"message",error.what()}});}
    }
};
#endif
}
int RunArduinoMonitor(const std::function<bool(const std::string&)>& validPort)
{
    std::mutex output;auto emit=[&](const JSON& value){std::lock_guard lock(output);std::cout<<value.dump()<<std::endl;};
    MONITOR monitor(emit);std::string baud="9600",line;bool hello=false;
    while(std::getline(std::cin,line))
    {
        std::istringstream fields(line);std::string command,a,b;fields>>command>>a>>b;
        std::string event=command=="HELLO"?"hello":command=="DESCRIBE"?"describe":command=="CONFIGURE"?"configure":
            command=="OPEN"?"open":command=="CLOSE"?"close":command=="QUIT"?"quit":"command_error";
        try
        {
            if(command=="HELLO") {hello=true;emit({{"eventType","hello"},{"protocolVersion",1},{"message","OK"}});continue;}
            if(!hello)throw std::runtime_error("HELLO must be the first command");
            if(command=="DESCRIBE")
            {
                JSON rates=JSON::array();for(const auto& [rate,value]:RATES)rates.push_back(rate);
                auto option=[](const auto& label,const auto& values,const auto& selected){return JSON{{"label",label},{"type","enum"},{"value",values},{"selected",selected}};};
                emit({{"eventType","describe"},{"message","OK"},{"port_description",{{"protocol","serial"},
                    {"configuration_parameters",{{"baudrate",option("Baud rate",rates,baud)},
                    {"dtr",option("DTR",JSON::array({"off"}),"off")},{"rts",option("RTS",JSON::array({"off"}),"off")}}}}}});
                continue;
            }
            if(command=="CONFIGURE")
            {
                if(a=="baudrate"&&RATES.contains(b)){monitor.Configure(b);baud=b;}
                else if((a!="dtr"&&a!="rts")||b!="off")throw std::runtime_error("Unsupported virtual serial setting");
            }
            else if(command=="OPEN")
            {if(!validPort(b))throw std::runtime_error("Unknown or offline CircuitAlive virtual serial port");monitor.Open(a,b,baud);}
            else if(command=="CLOSE"||command=="QUIT")monitor.Close();
            else throw std::runtime_error("Unknown command");
            emit({{"eventType",event},{"message","OK"}});if(command=="QUIT")break;
        }
        catch(const std::exception& error){emit({{"eventType",event},{"error",true},{"message",error.what()}});}
    }
    return 0;
}
}
