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
}
