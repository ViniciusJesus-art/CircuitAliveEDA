/* Scope guard for libslirp UDP host forwarding.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <span>

namespace CIRCUITALIVE
{
/** libslirp's restricted mode rejects UDP replies, and its loopback flag rejects
 * even an approved localhost UDP client. Admit only observed reverse tuples in
 * restricted mode. With outbound permission, block all other loopback/gateway
 * destinations before invoking libslirp. One canonical IPv4 interpretation:
 * no fragments, options, IPv6 or VLANs. Used solely on the backend I/O thread.
 */
class HOST_UDP_FORWARD_POLICY
{
    struct PEER{std::array<std::uint8_t,4> address;unsigned port;std::int64_t expires;};
    std::deque<PEER> m_peers;
    std::array<std::uint8_t,4> m_guest;
    unsigned m_port;
    bool m_outbound;
    static unsigned BE16(const std::uint8_t* p){return unsigned(p[0])*256+p[1];}
    static bool IPv4(std::span<const std::uint8_t> b){return b.size()>=34&&BE16(b.data()+12)==0x800
        &&b[14]==0x45&&BE16(b.data()+16)>=20&&BE16(b.data()+16)<=b.size()-14
        &&!(BE16(b.data()+20)&0xbfff);}
    static bool UDP(std::span<const std::uint8_t> b){return IPv4(b)&&b.size()>=42&&b[23]==17
        &&BE16(b.data()+16)>=28&&BE16(b.data()+38)==BE16(b.data()+16)-20;}
public:
    HOST_UDP_FORWARD_POLICY(std::array<std::uint8_t,4> guest,unsigned port,bool outbound):
        m_guest(guest),m_port(port),m_outbound(outbound){}
    void Observe(std::span<const std::uint8_t> b,std::int64_t now){
        if(!UDP(b)||!std::equal(m_guest.begin(),m_guest.end(),b.begin()+30)||BE16(b.data()+36)!=m_port)return;
        PEER peer{};std::copy_n(b.begin()+26,4,peer.address.begin());peer.port=BE16(b.data()+34);peer.expires=now+30000000000LL;
        std::erase_if(m_peers,[&](const auto& old){return old.expires<now||(old.address==peer.address&&old.port==peer.port);});
        if(m_peers.size()>=64)m_peers.pop_front();
        m_peers.push_back(peer);
    }
    bool Allows(std::span<const std::uint8_t> b,std::int64_t now) const{
        if(b.size()<14)return false;
        if(BE16(b.data()+12)==0x806)return true; // ARP cannot open OS connections.
        if(!IPv4(b))return false;
        const bool gateway=b[30]==10&&b[31]==0&&b[32]==2&&b[33]==2;
        const bool broadcast=b[30]==255&&b[31]==255&&b[32]==255&&b[33]==255;
        const bool udp=UDP(b);
        if(udp&&BE16(b.data()+34)==68&&BE16(b.data()+36)==67&&(gateway||broadcast))return true; // Internal DHCP.
        if(!std::equal(m_guest.begin(),m_guest.end(),b.begin()+26))return false;
        if(udp&&BE16(b.data()+34)==m_port&&std::any_of(m_peers.begin(),m_peers.end(),[&](const auto& peer){
            return peer.expires>=now&&peer.port==BE16(b.data()+36)&&std::equal(peer.address.begin(),peer.address.end(),b.begin()+30);}))return true;
        return m_outbound&&!gateway&&b[30]!=127&&b[30]!=0;
    }
};
}
