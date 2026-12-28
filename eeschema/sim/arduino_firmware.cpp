/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "arduino_firmware.h"
#include "platform_runtime.h"
#include <fstream>
#include <random>
#include <stdexcept>

namespace CIRCUITALIVE
{
namespace fs=std::filesystem;
fs::path ArduinoFirmwarePath(const std::string& directory,const std::string& identity)
{
    if(directory.empty())return {}; // Unsaved/headless circuits can remain session-only.
    std::string name;
    for(unsigned char c:identity)
        name+=((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-')?char(c):'_';
    if(name.empty()||name.size()>220)throw std::runtime_error("Invalid Arduino board identity");
    auto path=(fs::absolute(fs::u8path(directory))/"firmware"/"circuitalive"/(name+".bin")).lexically_normal();
    ValidateArduinoFirmwarePath(path);
    return path;
}
void ValidateArduinoFirmwarePath(const fs::path& path)
{
    if(path.empty())return;
    if(!path.is_absolute()||path!=path.lexically_normal()||path.extension()!=".bin"
        ||path.parent_path().filename()!="circuitalive"||path.parent_path().parent_path().filename()!="firmware")
        throw std::runtime_error("Invalid Arduino project firmware path");
    // An imported project must not redirect automatic saves through symlinks.
    for(auto p=path;p!=path.parent_path().parent_path().parent_path();p=p.parent_path())
        if(fs::is_symlink(fs::symlink_status(p)))
            throw std::runtime_error("Arduino firmware storage must not contain symbolic links: "+PathUtf8(p));
}
bool LoadArduinoFirmware(const fs::path& path,std::vector<std::uint8_t>& image,std::size_t bytes)
{
    if(path.empty())return false;
    ValidateArduinoFirmwarePath(path);
    if(!fs::exists(path))return false;
    const bool capacity=bytes==16384||bytes==32768||(bytes>=262144&&bytes<=16*1024*1024&&!(bytes&(bytes-1)));
    if(!capacity||fs::file_size(path)!=bytes)throw std::runtime_error("Saved firmware size does not match board: "+PathUtf8(path));
    std::ifstream stream(path,std::ios::binary);
    std::vector<std::uint8_t> data(bytes);
    if(!stream.read(reinterpret_cast<char*>(data.data()),data.size()))
        throw std::runtime_error("Cannot read saved Arduino firmware: "+PathUtf8(path));
    image=std::move(data);return true;
}
void SaveArduinoFirmware(const fs::path& path,const std::vector<std::uint8_t>& image)
{
    if(path.empty())return;
    ValidateArduinoFirmwarePath(path);
    const auto size=image.size();
    if(size!=16384&&size!=32768&&!(size>=262144&&size<=16*1024*1024&&!(size&(size-1))))
        throw std::runtime_error("Invalid board firmware image size");
    fs::create_directories(path.parent_path());
    // An exclusively-created staging directory avoids truncating pre-existing
    // files or following a symlink at a predictable temporary filename.
    const auto temporary=path.parent_path()/(".upload-"+std::to_string(ProcessId())+"-"+std::to_string(std::random_device{}()));
    if(!fs::create_directory(temporary))throw std::runtime_error("Cannot stage Arduino firmware upload");
    try
    {
        std::ofstream stream(temporary/"image",std::ios::binary);
        stream.write(reinterpret_cast<const char*>(image.data()),image.size());stream.close();
        if(!stream)throw std::runtime_error("Cannot save Arduino firmware: "+PathUtf8(path));
        ValidateArduinoFirmwarePath(path);
        ReplaceSavedFile(temporary/"image",path);
        fs::remove(temporary);
    }
    catch(...){std::error_code error;fs::remove_all(temporary,error);throw;}
}
}
