/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "host_bridge_arduino.h"
#include <cstdlib>
#include <cerrno>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#include <aclapi.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace CIRCUITALIVE
{
std::filesystem::path ArduinoRegistryDirectory()
{
#ifdef _WIN32
    const auto* base=_wgetenv(L"LOCALAPPDATA");
    if(!base||!*base)throw std::runtime_error("Cannot locate Arduino discovery directory");
    return std::filesystem::path(base)/"CircuitAliveEDA"/"arduino";
#else
    // Arduino IDE may run in Flatpak: XDG_RUNTIME_DIR is then private to the
    // sandbox, while an explicitly shared home and /dev/pts remain visible.
    const auto* base=std::getenv("HOME");
    if(base&&*base)return std::filesystem::path(base)/".circuitalive-arduino";
    return std::filesystem::temp_directory_path()/("circuitalive-arduino-"+std::to_string(getuid()));
#endif
}
void PrepareArduinoRegistryDirectory()
{
    const auto directory=ArduinoRegistryDirectory();
#ifdef _WIN32
    std::filesystem::create_directories(directory);
    if(GetFileAttributesW(directory.c_str())&FILE_ATTRIBUTE_REPARSE_POINT)
        throw std::runtime_error("Arduino discovery directory cannot be a reparse point");
    HANDLE token=nullptr;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))throw std::runtime_error("Cannot identify Arduino discovery owner");
    DWORD size=0;GetTokenInformation(token,TokenUser,nullptr,0,&size);
    std::vector<std::uint8_t> bytes(size);
    const bool read=GetTokenInformation(token,TokenUser,bytes.data(),size,&size)!=0;CloseHandle(token);
    if(!read)throw std::runtime_error("Cannot identify Arduino discovery owner");
    EXPLICIT_ACCESSW access{};access.grfAccessPermissions=FILE_ALL_ACCESS;access.grfAccessMode=SET_ACCESS;
    access.grfInheritance=SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    access.Trustee.TrusteeForm=TRUSTEE_IS_SID;access.Trustee.TrusteeType=TRUSTEE_IS_USER;
    access.Trustee.ptstrName=reinterpret_cast<LPWSTR>(reinterpret_cast<TOKEN_USER*>(bytes.data())->User.Sid);
    PACL acl=nullptr;
    if(SetEntriesInAclW(1,&access,nullptr,&acl)!=ERROR_SUCCESS)throw std::runtime_error("Cannot protect Arduino discovery directory");
    const auto result=SetNamedSecurityInfoW(const_cast<LPWSTR>(directory.c_str()),SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION|PROTECTED_DACL_SECURITY_INFORMATION,nullptr,nullptr,acl,nullptr);
    LocalFree(acl);
    if(result!=ERROR_SUCCESS)throw std::runtime_error("Cannot protect Arduino discovery directory");
#else
    if(mkdir(directory.c_str(),0700)&&errno!=EEXIST)throw std::runtime_error("Cannot create Arduino discovery directory");
    struct stat info{};
    if(lstat(directory.c_str(),&info)||!S_ISDIR(info.st_mode)||info.st_uid!=getuid()||(info.st_mode&077))
        throw std::runtime_error("Arduino discovery directory must be private to the current user");
#endif
}
std::vector<std::uint8_t> ArduinoPacket(ARDUINO_PACKET type,std::uint32_t generation,
                                      const std::vector<std::uint8_t>& bytes)
{
    std::vector<std::uint8_t> packet={static_cast<std::uint8_t>(type)};
    for(unsigned shift=0;shift<32;shift+=8)packet.push_back((generation>>shift)&255);
    packet.insert(packet.end(),bytes.begin(),bytes.end());return packet;
}
}
