/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace CIRCUITALIVE
{
/** Bounded ESP ROM/stub serial services. Standard esptool owns the toolchain
 * and image layout; writes are staged until a successful end/reset command.
 * Arbitrary downloaded RAM programs and protected eFuse operations are not run.
 */
class ESP_PROGRAMMER
{
public:
    using BYTES=std::vector<std::uint8_t>;
    using EXCHANGE=std::function<BYTES(const std::string&,const BYTES&)>;
    ESP_PROGRAMMER(std::string chip,std::size_t capacity,EXCHANGE);
    BYTES Input(const BYTES&);
    BYTES TakeSerial();
    void Disconnect();
    void Reset();
    bool Programming() const {return m_active;}
private:
    void Enter();
    void Commit();
    BYTES Command(const BYTES&);
    BYTES ReadNext();
    BYTES Reply(unsigned command,std::uint32_t value=0,BYTES data={},unsigned error=0) const;
    std::uint32_t ReadRegister(std::uint32_t) const;
    void WriteRegister(std::uint32_t,std::uint32_t,std::uint32_t);
    std::string m_chip;
    std::size_t m_capacity;
    EXCHANGE m_exchange;
    BYTES m_frame,m_serial,m_flash,m_compressed;
    std::map<std::uint32_t,std::uint32_t> m_registers;
    bool m_active=false,m_stub=false,m_escaped=false,m_receiving=false,m_dirty=false,m_deflate=false,m_eraseOnly=false;
    std::size_t m_offset=0,m_size=0,m_block=0,m_sequence=0,m_blocks=0,m_written=0;
    std::size_t m_readOffset=0,m_readSize=0,m_readSent=0,m_readBlock=0;
    unsigned m_baud=115200;
};
}
