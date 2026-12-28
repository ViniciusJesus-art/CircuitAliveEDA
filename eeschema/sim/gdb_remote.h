/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace CIRCUITALIVE
{
/** GDB RSP codec, independent of sockets/OS. Callback runs only on the runtime
 * owner at a confirmed frontier. No debugger thread touches CPU/QuickJS state.
 */
class GDB_REMOTE
{
public:
    using COMMAND=std::function<std::string(const std::string&)>;
    explicit GDB_REMOTE(COMMAND);
    std::vector<std::uint8_t> Input(const std::vector<std::uint8_t>&);
    std::vector<std::uint8_t> Poll();
    bool Halted() const {return m_halted;}
    bool Detached() const {return m_detached;}
private:
    COMMAND m_command;
    bool m_noAck=false,m_running=false,m_halted=true,m_fpu=false,m_escaped=false;
    bool m_detached=false;
    unsigned m_checksum=0,m_received=0,m_phase=0;
    std::size_t m_wireSize=0;
    std::string m_packet,m_last,m_output,m_target,m_memory;
    void Reply(const std::string&);
    void Handle(const std::string&);
    std::string StopReply();
};
}
