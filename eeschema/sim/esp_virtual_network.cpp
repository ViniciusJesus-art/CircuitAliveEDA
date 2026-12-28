/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "esp_virtual_network.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <stdexcept>
namespace CIRCUITALIVE
{
namespace
{
    using BYTES = std::vector<std::uint8_t>;
    unsigned U16( const BYTES& b, std::size_t p )
    {
        return ( unsigned( b[p] ) << 8 ) | b[p + 1];
    }
    std::uint32_t U32( const BYTES& b, std::size_t p )
    {
        return ( std::uint32_t( U16( b, p ) ) << 16 ) | U16( b, p + 2 );
    }
    void Put16( BYTES& b, std::size_t p, unsigned v )
    {
        b[p] = v >> 8;
        b[p + 1] = v;
    }
    void Put32( BYTES& b, std::size_t p, std::uint32_t v )
    {
        Put16( b, p, v >> 16 );
        Put16( b, p + 2, v );
    }
    unsigned Sum( const BYTES& b, std::size_t start, std::size_t size )
    {
        unsigned sum = 0;
        for( std::size_t i = 0; i < size; i += 2 )
            sum += ( unsigned( b[start + i] ) << 8 ) | ( i + 1 < size ? b[start + i + 1] : 0 );
        while( sum >> 16 )
            sum = ( sum & 65535 ) + ( sum >> 16 );
        return ( ~sum ) & 65535;
    }
    constexpr std::array<std::uint8_t, 6> SERVER_MAC{ 2, 0xca, 0, 0, 0, 1 };
    constexpr std::uint32_t               SERVER_IP = 0x0a000202;
    BYTES                                 ServerReply( const BYTES& packet, std::uint32_t address )
    {
        // Only DHCPv4 is terminated by the virtual medium. Application TCP/IP
        // remains in the guest firmware, including communication between MCUs.
        if( packet.size() < 14 + 20 + 8 + 240 || U16( packet, 12 ) != 0x0800 )
            return {};
        const unsigned ihl = ( packet[14] & 15 ) * 4;
        if( packet[14] >> 4 != 4 || ihl < 20 || packet.size() < 14 + ihl + 8 + 240 || packet[23] != 17
            || ( U16( packet, 20 ) & 0x3fff ) )
            return {};
        const auto udp = 14 + ihl, payload = udp + 8;
        if( U16( packet, udp ) != 68 || U16( packet, udp + 2 ) != 67 || packet[payload] != 1 || packet[payload + 1] != 1
            || packet[payload + 2] != 6 || U32( packet, payload + 236 ) != 0x63825363 )
            return {};
        const unsigned udpLength = U16( packet, udp + 4 );
        if( udpLength < 248 || udpLength > packet.size() - udp )
            return {};
        unsigned type = 0;
        for( std::size_t i = payload + 240; i < udp + udpLength; )
        {
            const auto option = packet[i++];
            if( option == 255 )
                break;
            if( !option )
                continue;
            if( i >= udp + udpLength )
                return {};
            const auto length = packet[i++];
            if( length > udp + udpLength - i )
                return {};
            if( option == 53 && length == 1 )
                type = packet[i];
            i += length;
        }
        if( type != 1 && type != 3 )
            return {};
        BYTES boot( 240, 0 );
        boot[0] = 2;
        boot[1] = 1;
        boot[2] = 6;
        std::copy_n( packet.begin() + payload + 4, 4, boot.begin() + 4 );
        std::copy_n( packet.begin() + payload + 10, 2, boot.begin() + 10 );
        Put32( boot, 16, address );
        Put32( boot, 20, SERVER_IP );
        std::copy_n( packet.begin() + payload + 28, 16, boot.begin() + 28 );
        Put32( boot, 236, 0x63825363 );
        const BYTES options{ 53,  1,    std::uint8_t( type == 1 ? 2 : 5 ),
                             54,  4,    10,
                             0,   2,    2,
                             51,  4,    0,
                             1,   0x51, 0x80,
                             1,   4,    255,
                             255, 255,  0,
                             3,   4,    10,
                             0,   2,    2,
                             255 };
        boot.insert( boot.end(), options.begin(), options.end() );
        boot.resize( std::max<std::size_t>( 300, boot.size() ), 0 );
        BYTES result( 14 + 20 + 8 + boot.size(), 0 );
        std::fill_n( result.begin(), 6, 255 );
        std::copy( SERVER_MAC.begin(), SERVER_MAC.end(), result.begin() + 6 );
        Put16( result, 12, 0x0800 );
        result[14] = 0x45;
        Put16( result, 16, result.size() - 14 );
        result[22] = 64;
        result[23] = 17;
        Put32( result, 26, SERVER_IP );
        Put32( result, 30, 0xffffffff );
        Put16( result, 24, Sum( result, 14, 20 ) );
        Put16( result, 34, 67 );
        Put16( result, 36, 68 );
        Put16( result, 38, boot.size() + 8 );
        std::copy( boot.begin(), boot.end(), result.begin() + 42 );
        return result;
    }
} // namespace
void ESP_VIRTUAL_NETWORK::Configure( const std::vector<PROGRAMMABLE_DEVICE_CONFIG>& devices )
{
    m_peers.clear();
    m_next = 0;
    std::set<std::string> real;
    for( const auto& device : devices )
        if( device.device == "host_wifi" )
        {
            const auto options = nlohmann::json::parse( device.optionsJson );
            if( options.value( "hostConnected", 1. ) == 1 )
                real.insert( options.value( "firmwareTarget", "" ) );
        }
    std::map<std::string, unsigned> leases;
    for( const auto& device : devices )
        if( ( device.device == "esp8266" || device.device == "esp32" ) && !real.contains( device.id ) )
        {
            const auto options = nlohmann::json::parse( device.optionsJson );
            const auto group = options.value( "wifiNetwork", "CircuitAlive" );
            if( device.device == "esp8266" && options.value( "networkSymbols", nlohmann::json::object() ).empty()
                &&options.value("espIde",0.)!=1 )
                continue;
            if( options.value( "hostWifiAttached", false ) )
                continue;
            if( group.size() > 256 )
                throw std::runtime_error( "ESP virtual network group is too long" );
            if( !group.empty() )
                m_peers.push_back( { device.id, group, 0x0a00020f + leases[group]++, {} } );
        }
}
void ESP_VIRTUAL_NETWORK::Transmit( std::size_t source, const HOST_NETWORK_FRAME& frame, double time )
{
    if( frame.bytes.size() < 14 || frame.bytes.size() > 1518 )
        throw std::runtime_error( "Invalid virtual ESP Ethernet frame" );
    auto enqueue = [&]( PEER& peer, const BYTES& bytes )
    {
        if( peer.incoming.size() >= 32 )
            throw std::runtime_error( "ESP virtual network receive queue overflow" );
        HOST_NETWORK_FRAME incoming;
        incoming.bytes = bytes;
        incoming.source = m_peers[source].id;
        incoming.acceptedTime = time;
        peer.incoming.push_back( std::move( incoming ) );
    };
    const auto reply = ServerReply( frame.bytes, m_peers[source].ip );
    if( !reply.empty() )
        enqueue( m_peers[source], reply );
    for( std::size_t i = 0; i < m_peers.size(); ++i )
        if( i != source && m_peers[i].group == m_peers[source].group )
            enqueue( m_peers[i], frame.bytes );
}
void ESP_VIRTUAL_NETWORK::Pump(
        double time, const std::function<bool( const std::string& )>& ready,
        const std::function<std::vector<HOST_NETWORK_FRAME>( const std::string&, const std::vector<HOST_NETWORK_FRAME>&,
                                                             const HOST_NETWORK_LINK& )>& exchange )
{
    if( time + 1e-15 < m_next || m_peers.empty() )
        return;
    m_next = time + QUANTUM;
    // Read the complete cohort before publishing outgoing frames to a peer.
    // Every delivery is charged to a confirmed solver time, independent of CPU
    // job order and thread scheduling.
    std::vector<std::pair<std::size_t, HOST_NETWORK_FRAME>> outgoing;
    for( std::size_t i = 0; i < m_peers.size(); ++i )
    {
        auto& peer = m_peers[i];
        if( !ready( peer.id ) )
            continue;
        std::vector<HOST_NETWORK_FRAME> input( peer.incoming.begin(), peer.incoming.end() );
        peer.incoming.clear();
        for( auto& packet : exchange( peer.id, input, { true, 0, {} } ) )
            outgoing.emplace_back( i, std::move( packet ) );
    }
    for( const auto& [source, packet] : outgoing )
        Transmit( source, packet, time );
}
} // namespace CIRCUITALIVE
