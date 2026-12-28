/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "arduino_socket.h"
#include "host_bridge_arduino.h"
#include "arduino_board.h"
#include "arduino_monitor.h"
#include "esp_monitor.h"
#include <nlohmann/json.hpp>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <iostream>
#include <map>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <process.h>
#endif
#ifndef _WIN32
#include <cerrno>
#include <csignal>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace
{
using JSON=nlohmann::json;
using PORTS=std::map<std::string,JSON>;
std::string espDiscovery;
PORTS Ports()
{
    PORTS ports;
    try
    {
        const auto directory=CIRCUITALIVE::ArduinoRegistryDirectory();
        if(!std::filesystem::is_directory(directory))return ports;
#ifndef _WIN32
        struct stat info{};
        if(lstat(directory.c_str(),&info)||!S_ISDIR(info.st_mode)||info.st_uid!=getuid()||(info.st_mode&077))return ports;
#endif
        for(const auto& file:std::filesystem::directory_iterator(directory))
        {
            try
            {
                if(file.path().extension()!=".json"||std::filesystem::is_symlink(file.symlink_status())
                    ||!file.is_regular_file()||file.file_size()>16384
                    ||std::filesystem::file_time_type::clock::now()-file.last_write_time()>std::chrono::seconds(10))continue;
                std::ifstream input(file.path());const auto record=JSON::parse(input);
#ifdef _WIN32
                const auto pid=record.at("pid").get<DWORD>();
                const auto process=OpenProcess(SYNCHRONIZE,FALSE,pid);
                if(!process)continue;
                const auto active=WaitForSingleObject(process,0)==WAIT_TIMEOUT;CloseHandle(process);
                if(!active)continue;
#else
                const auto pid=record.at("pid").get<long long>();
                // Flatpak has a different PID namespace. In that case the
                // private record's bounded heartbeat supplies crash expiry.
                if(pid<=0||pid>2147483647||(!std::filesystem::exists("/.flatpak-info")
                    &&kill(static_cast<pid_t>(pid),0)&&errno!=EPERM))continue;
#endif
                const auto port=record.at("port");const auto address=port.at("address").get<std::string>();
                const auto target=port.at("properties").at("programmer").get<std::string>();
                const auto board=port.at("properties").at("board").get<std::string>();
                const auto chip=port.at("properties").value("chip","");
                const bool esp=port.at("protocol")=="circuitalive-esp"&&(chip=="esp8266"||chip=="esp32");
                if(espDiscovery.empty()?esp:!esp||(!espDiscovery.empty()&&espDiscovery!="all"&&chip!=espDiscovery))continue;
                if((!esp&&(port.at("protocol")!="serial"||!board.starts_with("circuitalive_")||!CIRCUITALIVE::ArduinoBoard(board.substr(13))))
                    ||address.size()>256||!target.starts_with("127.0.0.1:"))continue;
                if(esp)
                {
                    if(address!="rfc2217://"+target)continue;
                    CIRCUITALIVE::ARDUINO_IO::Port(target);
                }
#ifdef _WIN32
                else {if(!address.starts_with("circuitalive:"))continue;
                    CIRCUITALIVE::ARDUINO_IO::Port(address.substr(13));}
#else
                else if(!address.starts_with("/dev/pts/"))continue;
#endif
                std::size_t used=0;const auto number=std::stoul(target.substr(10),&used);
                if(!number||number>65535||used!=target.size()-10)continue;
                ports.emplace(address,port);
            }
            catch(const std::exception&){} // Incomplete, expired or incompatible records are not ports.
        }
    }
    catch(const std::exception&){}
    return ports;
}
int Upload(int argc,char** argv)
{
    if(argc!=6)throw std::runtime_error("Usage: --upload PORT AVRDUDE AVRDUDE_CONFIG FIRMWARE_HEX");
    const auto ports=Ports();const auto found=ports.find(argv[2]);
    if(found==ports.end())throw std::runtime_error("Virtual board is offline. Start/resume the authorized CircuitAlive simulation.");
    const auto profile=found->second.at("properties").at("board").get<std::string>();
    const auto* board=CIRCUITALIVE::ArduinoBoard(profile.substr(13));
    if(!board)throw std::runtime_error("Unsupported Arduino board profile");
    const std::string endpoint="net:"+found->second.at("properties").at("programmer").get<std::string>();
    const char* arguments[]={argv[3],"-C",argv[4],"-p",board->avrdude.c_str(),"-c","stk500v1","-P",endpoint.c_str(),
        "-b","115200","-D",nullptr,nullptr};
    const std::string image="-Uflash:w:"+std::string(argv[5])+":i";arguments[12]=image.c_str();
#ifdef _WIN32
    // Spawn directly (no command shell); preserve spaces and Unicode paths.
    std::vector<std::wstring> wide;
    for(const auto* argument:arguments)if(argument)wide.push_back(std::filesystem::u8path(argument).wstring());
    const auto executable=wide[0];
    // The CRT spawn API joins argv with spaces before CreateProcess. Quote
    // according to the Windows argv rules, including trailing backslashes.
    for(auto& argument:wide)
    {
        std::wstring quoted=L"\"";unsigned slashes=0;
        for(const auto c:argument)
        {
            if(c==L'\\'){++slashes;continue;}
            quoted.append(c==L'"'?slashes*2+1:slashes,L'\\');slashes=0;quoted+=c;
        }
        quoted.append(slashes*2,L'\\');quoted+=L'"';argument=std::move(quoted);
    }
    std::vector<const wchar_t*> pointers;for(const auto& argument:wide)pointers.push_back(argument.c_str());pointers.push_back(nullptr);
    const auto result=_wspawnv(_P_WAIT,executable.c_str(),pointers.data());
    if(result<0)throw std::runtime_error("Cannot start the Arduino AVR Boards avrdude tool");
    return static_cast<int>(result);
#else
    execv(argv[3],const_cast<char* const*>(arguments));
    throw std::runtime_error("Cannot start the Arduino AVR Boards avrdude tool");
#endif
}
}
int DiscoveryMain(int argc,char** argv)
{
    try
    {
        if(argc==3&&std::string(argv[1])=="--esp-discovery")
        {espDiscovery=argv[2];if(espDiscovery!="esp8266"&&espDiscovery!="esp32")throw std::runtime_error("Unknown ESP discovery family");argc=1;}
        if(argc==2&&(std::string(argv[1])=="--esp-list"||std::string(argv[1])=="--esp-monitor"))espDiscovery="all";
        if(argc>1&&std::string(argv[1])=="--upload")return Upload(argc,argv);
        if(argc==2&&std::string(argv[1])=="--monitor")
            return CIRCUITALIVE::RunArduinoMonitor([](const auto& port){return Ports().contains(port);});
        if(argc==2&&std::string(argv[1])=="--esp-monitor")
            return CIRCUITALIVE::RunEspMonitor([](const auto& port){return Ports().contains(port);});
        if(argc>1&&(std::string(argv[1])=="--list"||std::string(argv[1])=="--esp-list"))
        {JSON ports=JSON::array();for(const auto& [id,port]:Ports())ports.push_back(port);std::cout<<ports.dump()<<std::endl;return 0;}
        if(argc!=1)throw std::runtime_error("Usage: circuitalive-arduino-discovery [--list | --upload ...]");
        std::mutex mutex,output;std::condition_variable wake;bool quit=false,started=false,sync=false;
        auto emit=[&](const JSON& value){std::lock_guard lock(output);std::cout<<value.dump()<<std::endl;};
        PORTS known;
        auto scan=[&]
        {
            const auto current=Ports();
            if(sync)
            {
                for(const auto& [id,port]:known)if(!current.contains(id)||current.at(id)!=port)
                    emit({{"eventType","remove"},{"port",port}});
                for(const auto& [id,port]:current)if(!known.contains(id)||known.at(id)!=port)
                    emit({{"eventType","add"},{"port",port}});
            }
            known=current;
        };
        std::thread poll([&]
        {
            std::unique_lock lock(mutex);
            while(!quit){if(started)scan();wake.wait_for(lock,std::chrono::milliseconds(250),[&]{return quit;});}
        });
        std::string line;bool hello=false;
        while(std::getline(std::cin,line))
        {
            if(!line.empty()&&line.back()=='\r')line.pop_back();
            std::lock_guard lock(mutex);
            if(line.starts_with("HELLO "))
            {hello=true;emit({{"eventType","hello"},{"protocolVersion",1},{"message","OK"}});}
            else if(!hello)emit({{"eventType","command_error"},{"error",true},{"message","HELLO must be the first command"}});
            else if(line=="START"||line=="START_SYNC")
            {
                started=true;sync=line=="START_SYNC";known.clear();
                emit({{"eventType",sync?"start_sync":"start"},{"message","OK"}});scan();
            }
            else if(line=="STOP")
            {started=sync=false;known.clear();emit({{"eventType","stop"},{"message","OK"}});}
            else if(line=="LIST")
            {
                JSON result={{"eventType","list"},{"ports",JSON::array()}};
                if(started){scan();for(const auto& [id,port]:known)result["ports"].push_back(port);}
                else {result["error"]=true;result["message"]="Discovery has not started";}
                emit(result);
            }
            else if(line=="QUIT"){emit({{"eventType","quit"},{"message","OK"}});break;}
            else emit({{"eventType","command_error"},{"error",true},{"message","Unknown command"}});
        }
        {std::lock_guard lock(mutex);quit=true;}wake.notify_one();poll.join();return 0;
    }
    catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
#ifdef _WIN32
int wmain(int argc,wchar_t** argv)
{
    std::vector<std::string> arguments;
    for(int i=0;i<argc;i++){const auto bytes=std::filesystem::path(argv[i]).u8string();arguments.emplace_back(bytes.begin(),bytes.end());}
    std::vector<char*> pointers;for(auto& argument:arguments)pointers.push_back(argument.data());
    return DiscoveryMain(argc,pointers.data());
}
#else
int main(int argc,char** argv){return DiscoveryMain(argc,argv);}
#endif
