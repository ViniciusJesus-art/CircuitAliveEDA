/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "arduino_integration.h"
#include <sim/platform_runtime.h>
#include <fstream>
#include <sstream>
#include <set>
#include <array>
#include <vector>
#include <nlohmann/json.hpp>

namespace CIRCUITALIVE
{
// Read configuration as data only. Never execute a CLI or recipes from a sketchbook.
std::filesystem::path FindArduinoSketchbook(const std::filesystem::path& home)
{
    std::set<std::filesystem::path> configured;
    bool unresolved=false;
    for(const auto& config:{home/".arduinoIDE"/"arduino-cli.yaml",
            home/".var/app/cc.arduino.IDE2/.arduinoIDE/arduino-cli.yaml",
            home/".var/app/cc.arduino.IDE2/config/arduino-ide/arduino-cli.yaml"})
    {
        std::ifstream input(config);
        if(!input)continue;
        const std::string text((std::istreambuf_iterator<char>(input)),{});
        std::string user;
        try
        {
            const auto json=nlohmann::json::parse(text);
            if(json.contains("directories"))user=json.at("directories").value("user",std::string{});
        }
        catch(const nlohmann::json::exception&)
        {
            // Arduino CLI's ordinary block YAML. Unsupported scalar forms fall
            // back to the folder picker rather than guessing a write location.
            std::istringstream lines(text);
            std::string line;
            bool directories=false;
            while(std::getline(lines,line))
            {
                if(!line.empty()&&line.back()=='\r')line.pop_back();
                if(line=="directories:"){directories=true;continue;}
                if(line.starts_with("directories:")){unresolved=true;break;}
                if(!line.empty()&&line[0]!=' '&&line[0]!='#')directories=false;
                const auto first=line.find_first_not_of(' ');
                if(!directories||first==std::string::npos||line.compare(first,5,"user:")!=0)continue;
                user=line.substr(first+5);
                const auto start=user.find_first_not_of(" \t");
                user=start==std::string::npos?std::string{}:user.substr(start);
                const auto end=user.find_last_not_of(" \t");
                if(end!=std::string::npos)user.resize(end+1);
                if(!user.empty()&&user.front()=='"')
                {
                    try{user=nlohmann::json::parse(user).get<std::string>();}
                    catch(const nlohmann::json::exception&){user.clear();unresolved=true;}
                }
                else if(!user.empty()&&user.front()=='\'')
                {
                    if(user.size()<2||user.back()!='\''||user.find("''")!=std::string::npos)
                    {user.clear();unresolved=true;}
                    else user=user.substr(1,user.size()-2);
                }
                else if(user.find_first_of("#{}[]&*!|>")!=std::string::npos)
                {user.clear();unresolved=true;}
                break;
            }
        }
        if(!user.empty())
        {
            const auto path=std::filesystem::u8path(user);
            if(path.is_absolute()&&std::filesystem::is_directory(path))
                configured.insert(std::filesystem::weakly_canonical(path));
            else unresolved=true;
        }
    }
    if(!unresolved&&configured.size()==1)return *configured.begin();
    // A manually selected sketchbook is persisted in user settings, never in
    // an untrusted schematic. Explicit IDE configuration takes precedence.
    try
    {
        std::ifstream saved(home/".circuitalive"/"arduino-integration.json");
        if(saved)
        {
            const auto path=std::filesystem::u8path(nlohmann::json::parse(saved).at("sketchbook").get<std::string>());
            if(path.is_absolute()&&std::filesystem::is_directory(path))return path;
        }
    }
    catch(const nlohmann::json::exception&){}
    if(unresolved||configured.size()>1)return {};
    const auto defaults=home/
#ifdef _WIN32
        "Documents"/
#endif
        "Arduino";
    return std::filesystem::is_directory(defaults)?defaults:std::filesystem::path{};
}

namespace
{
bool SameFile(const std::filesystem::path& a,const std::filesystem::path& b)
{
    if(!std::filesystem::is_regular_file(a)||!std::filesystem::is_regular_file(b)
        ||std::filesystem::file_size(a)!=std::filesystem::file_size(b))return false;
    std::ifstream first(a,std::ios::binary),second(b,std::ios::binary);
    std::array<char,16384> x,y;
    while(first&&second)
    {
        first.read(x.data(),x.size());second.read(y.data(),y.size());
        if(first.gcount()!=second.gcount()||!std::equal(x.begin(),x.begin()+first.gcount(),y.begin()))return false;
    }
    return first.eof()&&second.eof();
}
std::vector<std::filesystem::path> HelperFiles(const std::filesystem::path& helper)
{
    std::vector<std::filesystem::path> files{helper};
#ifdef _WIN32
    // The IDE launches its copy outside our bin directory. Ship the app-local
    // MSVC runtime too, so a clean Windows install needs no global redist.
    for(const auto* name:{"msvcp140.dll","msvcp140_atomic_wait.dll","vcruntime140.dll","vcruntime140_1.dll"})
        if(std::filesystem::is_regular_file(helper.parent_path()/name))files.push_back(helper.parent_path()/name);
#endif
    return files;
}
}
void RememberArduinoSketchbook(const std::filesystem::path& home,const std::filesystem::path& sketchbook)
{
    const auto directory=home/".circuitalive";
    std::filesystem::create_directories(directory);
    const auto value=nlohmann::json{{"sketchbook",PathUtf8(sketchbook)}};
    {
        std::ifstream previous(directory/"arduino-integration.json");
        try{if(previous&&nlohmann::json::parse(previous)==value)return;}
        catch(const nlohmann::json::exception&){}
    }
    const auto temporary=directory/("arduino-integration-"+std::to_string(ProcessId())+".tmp");
    std::ofstream output(temporary);
    output<<value.dump(2)<<"\n";output.close();
    if(!output)throw std::runtime_error("Cannot save Arduino IDE integration settings");
    ReplaceSavedFile(temporary,directory/"arduino-integration.json");
}
bool ArduinoIntegrationCurrent(const std::filesystem::path& sketchbook,
    const std::filesystem::path& source,const std::filesystem::path& helper)
{
    const auto target=sketchbook/"hardware"/"circuitalive"/"avr";
    if(!(std::filesystem::is_regular_file(target/"circuitalive-platform.txt")
        &&SameFile(source/"boards.txt",target/"boards.txt")&&SameFile(source/"platform.txt",target/"platform.txt")
        &&SameFile(helper,target/"tools"/ARDUINO_DISCOVERY_NAME)))return false;
    for(const auto& file:HelperFiles(helper))
        if(file!=helper&&!SameFile(file,target/"tools"/file.filename()))return false;
    return true;
}
void InstallArduinoIntegration(const std::filesystem::path& sketchbook,
    const std::filesystem::path& source,const std::filesystem::path& helper)
{
    // Source paths are supplied only by the application, never by a .casim.
    const auto target=sketchbook/"hardware"/"circuitalive"/"avr";
    if(!std::filesystem::is_regular_file(source/"boards.txt")||!std::filesystem::is_regular_file(source/"platform.txt")
        ||!std::filesystem::is_regular_file(helper))
        throw std::runtime_error("Arduino integration files are missing from this installation");
    if(std::filesystem::exists(target)&&!std::filesystem::exists(target/"circuitalive-platform.txt"))
        throw std::runtime_error("The selected Arduino platform folder already contains an unrelated installation");
    std::filesystem::create_directories(target/"tools");
    std::ofstream marker(target/"circuitalive-platform.txt");marker<<"CircuitAlive Arduino integration 0.1\n";marker.close();
    if(!marker)throw std::runtime_error("Cannot write Arduino integration marker");
    for(const auto& name:{"boards.txt","platform.txt"})
    {
        const auto staged=target/(std::string(name)+".new");
        std::filesystem::copy_file(source/name,staged,std::filesystem::copy_options::overwrite_existing);
        ReplaceSavedFile(staged,target/name);
    }
    for(const auto& file:HelperFiles(helper))
    {
        const auto destination=target/"tools"/(file==helper?std::filesystem::path(ARDUINO_DISCOVERY_NAME):file.filename());
        if(SameFile(file,destination))continue;
        auto staged=destination;staged+=".new";
        std::filesystem::copy_file(file,staged,std::filesystem::copy_options::overwrite_existing);
        ReplaceSavedFile(staged,destination);
    }
}

std::vector<std::filesystem::path> FindArduinoDataDirectories(const std::filesystem::path& home)
{
    std::set<std::filesystem::path> paths;
    for(const auto& config:{home/".arduinoIDE/arduino-cli.yaml",home/".arduino15/arduino-cli.yaml",
        home/".var/app/cc.arduino.IDE2/.arduinoIDE/arduino-cli.yaml",
        home/".var/app/cc.arduino.IDE2/config/arduino-ide/arduino-cli.yaml"})
    {
        std::ifstream input(config);if(!input)continue;
        const std::string text((std::istreambuf_iterator<char>(input)),{});std::string directory;
        try{directory=nlohmann::json::parse(text).value("directories",nlohmann::json::object()).value("data","");}
        catch(const nlohmann::json::exception&)
        {
            std::istringstream lines(text);std::string line;bool inDirectories=false;
            while(std::getline(lines,line))
            {
                if(!line.empty()&&line.back()=='\r')line.pop_back();
                if(line=="directories:"){inDirectories=true;continue;}
                if(!line.empty()&&line.front()!=' '&&line.front()!='#')inDirectories=false;
                const auto first=line.find_first_not_of(' ');
                if(!inDirectories||first==std::string::npos||line.compare(first,5,"data:")!=0)continue;
                directory=line.substr(first+5);const auto start=directory.find_first_not_of(" \t");
                directory=start==std::string::npos?"":directory.substr(start);
                const auto end=directory.find_last_not_of(" \t");if(end!=std::string::npos)directory.resize(end+1);
                if(directory.size()>=2&&directory.front()=='"')
                {try{directory=nlohmann::json::parse(directory);}catch(...){directory.clear();}}
                else if(directory.size()>=2&&directory.front()=='\''&&directory.back()=='\'')directory=directory.substr(1,directory.size()-2);
                else if(directory.find_first_of("#{}[]&*!|>")!=std::string::npos)directory.clear();
                break;
            }
        }
        if(!directory.empty())
        {const auto path=std::filesystem::u8path(directory);if(path.is_absolute()&&std::filesystem::is_directory(path))paths.insert(path);}
    }
    for(const auto& path:{home/".arduino15",home/"AppData/Local/Arduino15",home/"AppData/Roaming/Arduino15",
        home/".var/app/cc.arduino.IDE2/.arduino15"})
        if(std::filesystem::is_directory(path))paths.insert(path);
    return {paths.begin(),paths.end()};
}
namespace
{
std::vector<std::pair<std::filesystem::path,std::string>> EspPlatforms(const std::filesystem::path& data)
{
    std::vector<std::pair<std::filesystem::path,std::string>> result;
    for(const auto* chip:{"esp8266","esp32"})
    {
        const auto root=data/"packages"/chip/"hardware"/chip;
        if(std::filesystem::is_directory(root))for(const auto& version:std::filesystem::directory_iterator(root))
            if(version.is_directory()&&std::filesystem::is_regular_file(version.path()/"platform.txt"))
                result.emplace_back(version.path(),chip);
    }
    return result;
}
std::string EspOverlay(const std::filesystem::path& platform,const std::string& chip,const std::filesystem::path& helper)
{
    const auto executable=PathUtf8(helper.lexically_normal());
    if(executable.find_first_of("\n\r\"")!=std::string::npos)throw std::runtime_error("Unsupported IDE helper path");
    auto portable=executable;std::replace(portable.begin(),portable.end(),'\\','/');
    std::ifstream input(platform/"platform.local.txt");std::string text((std::istreambuf_iterator<char>(input)),{});
    const std::string begin="# BEGIN CIRCUITALIVE ESP SERIAL",end="# END CIRCUITALIVE ESP SERIAL";
    const auto first=text.find(begin);
    if(first!=std::string::npos)
    {
        const auto last=text.find(end,first);
        if(last==std::string::npos||text.find(begin,first+begin.size())!=std::string::npos)
            throw std::runtime_error("Incomplete CircuitAlive ESP platform.local.txt block");
        auto after=last+end.size();if(after<text.size()&&text[after]=='\r')++after;if(after<text.size()&&text[after]=='\n')++after;
        text.erase(first,after-first);
    }
    if(!text.empty()&&text.back()!='\n')text+='\n';
    std::ifstream original(platform/"platform.txt");
    const std::string platformText((std::istreambuf_iterator<char>(original)),{});
    const auto existing=platformText+text;
    text+=begin+"\n";
    // Adding a discovery/monitor disables Arduino's legacy implicit defaults.
    // Preserve discovery and monitoring of the user's physical ESP boards.
    if(existing.find("pluggable_discovery.")==std::string::npos)
        text+="pluggable_discovery.required.0=builtin:serial-discovery\npluggable_discovery.required.1=builtin:mdns-discovery\n";
    if(existing.find("pluggable_monitor.")==std::string::npos)
        text+="pluggable_monitor.required.serial=builtin:serial-monitor\n";
    // Arduino de-duplicates discovery IDs globally, across installed cores.
    text+="pluggable_discovery.circuitalive"+chip+".pattern=\""+portable+"\" --esp-discovery "+chip
        +"\npluggable_monitor.pattern.circuitalive-esp=\""+portable+"\" --esp-monitor\n"
        +"upload.tool.circuitalive-esp="+(chip=="esp8266"?"esptool":"esptool_py")+"\n"+end+"\n";
    return text;
}
std::string EspBoardsOverlay(const std::filesystem::path& platform,const std::string& chip)
{
    std::ifstream input(platform/"boards.local.txt");std::string text((std::istreambuf_iterator<char>(input)),{});
    const std::string begin="# BEGIN CIRCUITALIVE ESP SERIAL",end="# END CIRCUITALIVE ESP SERIAL";
    const auto first=text.find(begin);
    if(first!=std::string::npos)
    {
        const auto last=text.find(end,first);
        if(last==std::string::npos||text.find(begin,first+begin.size())!=std::string::npos)
            throw std::runtime_error("Incomplete CircuitAlive ESP boards.local.txt block");
        auto after=last+end.size();if(after<text.size()&&text[after]=='\r')++after;if(after<text.size()&&text[after]=='\n')++after;
        text.erase(first,after-first);
    }
    if(!text.empty()&&text.back()!='\n')text+='\n';text+=begin+"\n";
    std::ifstream boards(platform/"boards.txt");
    const std::string definitions((std::istreambuf_iterator<char>(boards)),{});
    const auto existing=definitions+text;
    std::istringstream lines(definitions);std::string line;std::set<std::string> ids;
    while(std::getline(lines,line))
    {
        const auto at=line.find(".name=");if(at==std::string::npos||!at)continue;
        const auto id=line.substr(0,at);
        if(id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")==std::string::npos)ids.insert(id);
    }
    for(const auto& id:ids)
    {
        text+=id+".upload.tool.circuitalive-esp="+(chip=="esp8266"?"esptool":"esptool_py")+"\n";
        unsigned index=0;
        while(existing.find(id+".upload_port."+std::to_string(index)+".")!=std::string::npos)
            if(++index>65535)throw std::runtime_error("ESP board identification set exceeds its bound");
        text+=id+".upload_port."+std::to_string(index)+".board="+chip+":"+chip+":"+id+"\n";
    }
    return text+end+"\n";
}
}
bool EspArduinoIntegrationCurrent(const std::filesystem::path& data,const std::filesystem::path& helper)
{
    for(const auto& [platform,chip]:EspPlatforms(data))
    {
        std::ifstream file(platform/"platform.local.txt");const std::string actual((std::istreambuf_iterator<char>(file)),{});
        if(actual!=EspOverlay(platform,chip,helper))return false;
        std::ifstream boards(platform/"boards.local.txt");const std::string boardText((std::istreambuf_iterator<char>(boards)),{});
        if(boardText!=EspBoardsOverlay(platform,chip))return false;
    }
    return true;
}
void InstallEspArduinoIntegration(const std::filesystem::path& data,const std::filesystem::path& helper)
{
    if(!std::filesystem::is_regular_file(helper))throw std::runtime_error("Missing ESP discovery/monitor helper");
    for(const auto& [platform,chip]:EspPlatforms(data))
    {
        for(const auto& [name,expected]:{std::pair{"platform.local.txt",EspOverlay(platform,chip,helper)},
            std::pair{"boards.local.txt",EspBoardsOverlay(platform,chip)}})
        {
            const auto destination=platform/name;
            std::ifstream input(destination);const std::string actual((std::istreambuf_iterator<char>(input)),{});
            if(actual==expected)continue;
            if(std::filesystem::is_symlink(std::filesystem::symlink_status(destination)))
                throw std::runtime_error("ESP local integration files must not be symbolic links");
            auto temporary=destination;temporary+=".circuitalive-"+std::to_string(ProcessId())+".tmp";
            {std::ofstream file(temporary,std::ios::binary);file<<expected;file.close();if(!file)throw std::runtime_error("Cannot install ESP serial discovery");}
            ReplaceSavedFile(temporary,destination);
        }
    }
}
}
