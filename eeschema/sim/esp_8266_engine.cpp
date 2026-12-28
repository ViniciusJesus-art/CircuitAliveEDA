/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "esp_engine.h"
#include "esp_8266_profile.h"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <stdexcept>
extern "C"
{
#include "emu.h"
#include "net.h"
    unsigned soc_uart_baud( int );
    int      soc_uart_on_pad( int );
    void     soc_pin_state( int, int*, char* );
    unsigned ca_esp8266_route( unsigned, unsigned );
    void     ca_esp8266_identity( std::uint32_t );
    unsigned ca_esp8266_pin_drive( unsigned );
}
namespace CIRCUITALIVE::ESP
{
namespace
{
    class ESP8266 final : public ENGINE
    {
    public:
        std::vector<std::uint8_t>             flash;
        std::vector<std::uint8_t>             networkImage;
        std::array<double, 40>                voltages{};
        std::deque<std::vector<std::uint8_t>> outgoing;
        bool                                  reset = true, cold = true, network = false, link = false, started = false;
        bool                                  spiActive = false;
        unsigned                              clock = 80;
        std::uint32_t                         identity = 0;
        double                                deadline = 0, logicalTime = 0;
        double                                supply = 3.3;
        JSON                                  symbols;
        void Configure( const JSON& config, const std::vector<std::uint8_t>& image ) override
        {
            const auto hz = config.at( "clockHz" ).get<double>();
            if( hz != 80000000. && hz != 160000000. )
                throw std::runtime_error( "ESP8266 CPU clock must be 80 or 160 MHz" );
            clock = unsigned( hz / 1e6 );
            flash = image;
            E.flash = flash.data();
            E.flash_size = flash.size();
            E.chip_profile = chip_profile_find( "esp8266" );
            identity = 2166136261u;
            for( unsigned char c : config.value( "id", std::string( "esp8266" ) ) )
            {
                identity ^= c;
                identity *= 16777619u;
            }
            char reason[256];
            if( !chip_profile_validate( E.chip_profile, E.flash_size, E.flash_size, reason, sizeof( reason ) ) )
                throw std::runtime_error( reason );
            unsigned capacityExponent = 0;
            for( auto bytes = flash.size(); bytes > 1; bytes >>= 1 )
                ++capacityExponent;
            E.flash_id = 0x0040ef | ( capacityExponent << 16 );
            E.strict = true;
            E.tpc = 160 / clock;
            E.cpu_mhz = clock;
            E.ccomp_tick = UINT64_MAX;
            E.reset_reason = 1;
            symbols = config.value( "networkSymbols", JSON::object() );
            const bool suppliedProfile=!symbols.empty();
            if(symbols.empty())symbols=Esp8266NetworkSymbols(flash);
            if( !symbols.empty() )
            {
                const auto bytes = suppliedProfile?config.value( "networkImageBytes", 0u ):flash.size();
                if( !bytes || bytes > flash.size() )
                    throw std::runtime_error( "ESP8266 network symbols need an image-bound CAESP bundle" );
                networkImage.assign( flash.begin(), flash.begin() + bytes );
            }
            if( suppliedProfile && config.value( "networkSdk", "" ) != "arduino-esp8266-3.1.2" )
                throw std::runtime_error( "ESP8266 virtual station requires Arduino 3.1.2/lwIP2 symbols" );
            rom_init();
            soc_power_on();
        }
        double Now() const override { return std::max( logicalTime, double( E.tick ) / 160000000. ); }
        void   Deadline( double time ) override
        {
            deadline = time;
            E.slice_end = std::uint64_t( std::max( 0., time ) * 160000000. );
            if( E.slice_end <= E.tick )
                E.slice_end = E.tick + 1;
            soc_schedule();
        }
        void Inputs( const std::array<double, 40>& inputs, double vcc ) override
        {
            voltages = inputs;
            supply = vcc;
            for( unsigned i = 0; i < 17; ++i )
                soc_set_input( i, inputs[i] >= vcc * .5 );
        }
        void Reset( bool power ) override
        {
            reset = true;
            cold |= power;
        }
        void SetupNetwork()
        {
            outgoing.clear();
            net_disable();
            net_clear_symbols();
            network = false;
            if( symbols.empty() )
                return;
            for( std::size_t i = 0; i < networkImage.size(); ++i )
                if( i != 2 && networkImage[i] != flash[i] )
                    throw std::runtime_error(
                            "ESP8266 executable flash changed: restart with the updated firmware before using Wi-Fi" );
            for( const auto& [name, address] : symbols.items() )
                if( !address.is_number_unsigned() || !net_set_symbol( name.c_str(), address.get<std::uint32_t>() ) )
                    throw std::runtime_error( "Invalid ESP8266 network symbol: " + name );
            net_backend_t backend{};
            backend.ctx = this;
            backend.send = []( void* p, const std::uint8_t* data, std::size_t size )
            {
                auto& self = *static_cast<ESP8266*>( p );
                if( !self.link || self.outgoing.size() >= 32 || size < 14 || size > 1518 )
                    return false;
                self.outgoing.emplace_back( data, data + size );
                return true;
            };
            backend.reset = []( void* p, std::uint64_t )
            {
                static_cast<ESP8266*>( p )->outgoing.clear();
            };
            char error[256];
            if( !net_enable( &backend, error, sizeof( error ) ) )
                throw std::runtime_error( error );
            net_reset( E.boot_count );
            E.entry_hook = net_hook;
            E.guest_service = net_service_guest;
            network = true;
        }
        void Run() override
        {
            started = true;
            for( ;; )
            {
                const int reason = setjmp( E.reset_jmp );
                if( reason || reset )
                {
                    const bool rtc = !cold;
                    reset = false;
                    cold = false;
                    ++E.boot_count;
                    E.tick_epoch = E.tick;
                    E.boot_cycles = E.cycles;
                    E.stop = STOP_NONE;
                    soc_reset( rtc );
                    ca_esp8266_identity( identity );
                    rom_boot();
                    cpu_set_freq( clock );
                    Inputs( voltages, supply );
                    SetupNetwork();
                    Deadline( deadline );
                }
                cpu_run( 0 );
            }
        }
        JSON Network( const JSON& frames, bool connected ) override
        {
            connected = connected && Powered();
            if( !frames.is_array() || frames.size() > 32 )
                throw std::runtime_error( "Invalid ESP network batch" );
            link = connected;
            if( !frames.empty() && !network )
                throw std::runtime_error( "ESP8266 virtual Wi-Fi requires a recognized Arduino 3.1.2/lwIP2 firmware" );
            for( const auto& frame : frames )
            {
                const auto data = frame.get<std::vector<std::uint8_t>>();
                if( data.size() < 14 || data.size() > 1518 )
                    throw std::runtime_error( "Invalid ESP Ethernet frame" );
                if( link )
                    net_receive( E.boot_count, data.data(), data.size() );
            }
            JSON result = JSON::array();
            while( !outgoing.empty() )
            {
                if( link )
                    result.push_back( { { "at", Now() }, { "bytes", outgoing.front() } } );
                outgoing.pop_front();
            }
            return result;
        }
        std::vector<std::uint8_t> Flash() override { return flash; }
        unsigned Baud( unsigned port ) const override { return port < 2 ? soc_uart_baud( port ) : 0; }
        int      Route( const std::string& peripheral, const std::string& role ) const override
        {
            if( peripheral == "UART0" )
                return int( ca_esp8266_route( 0, role == "TX" ? 0 : 1 ) );
            if( peripheral == "UART1" && role == "TX" )
                return soc_uart_on_pad( 1 ) ? 2 : -1;
            if( peripheral == "SPI0" )
                return role == "SCK" ? 14 : role == "MOSI" ? 13 : role == "MISO" ? 12 : 15;
            return -1;
        }
        void Receive( unsigned port, std::uint8_t value ) override
        {
            if( port < 2 )
                soc_uart_rx( port, &value, 1 );
        }
        void StallUntil( double time ) override
        {
            logicalTime = time;
            const auto tick = std::uint64_t( time * 160000000. );
            if( tick > E.tick )
            {
                E.cycles += ( tick - E.tick ) / std::max( 1u, E.tpc );
                E.tick = tick;
            }
        }
        JSON Debug( const JSON& command ) override
        {
            const auto op = command.value( "operation", "" );
            if( op == "status" )
                return { { "pc", C.pc }, { "halted", false }, { "architecture", "xtensa:lx106" } };
            if( op == "registers" )
            {
                JSON regs = JSON::array();
                for( auto a : C.a )
                    regs.push_back( a );
                regs.push_back( C.pc );
                regs.push_back( C.ps );
                regs.push_back( C.sar );
                return { { "registers", regs } };
            }
            if( op == "readMemory" )
            {
                const auto address = command.at( "address" ).get<std::uint32_t>(),
                           length = command.at( "length" ).get<unsigned>();
                if( length > 16384 )
                    throw std::runtime_error( "ESP debug read exceeds its bound" );
                JSON bytes = JSON::array();
                for( unsigned i = 0; i < length; ++i )
                    bytes.push_back( hle_rd8( address + i ) );
                return { { "bytes", bytes } };
            }
            throw std::runtime_error( "Unsupported ESP8266 debug operation" );
        }
    };
} // namespace
std::unique_ptr<ENGINE> Create8266()
{
    return std::make_unique<ESP8266>();
}
bool Reset8266()
{
    return static_cast<ESP8266&>( Engine() ).reset;
}
void Spi8266( std::uint32_t* regs )
{
    auto& self = static_cast<ESP8266&>( Engine() );
    self.spiActive = true;
    const auto     user = regs[0x18 / 4], user1 = regs[0x1c / 4], clock = regs[0x14 / 4], ctrl = regs[0x08 / 4];
    const bool     cpol = regs[0x2c / 4] & ( 1u << 29 ), cpha = ( ( user >> 7 ) & 1 ) ^ cpol, lsb = ctrl & ( 1u << 26 );
    const double   half = clock & ( 1u << 31 ) ? 1. / 160000000.
                                               : double( ( ( clock >> 18 ) & 8191 ) + 1 )
                                                         * ( ( ( clock >> 12 ) & 63 ) + 1 ) / 160000000.;
    const unsigned bits = std::max( user & ( 1u << 27 ) ? ( ( user1 >> 17 ) & 511 ) + 1 : 0,
                                    user & ( 1u << 28 ) ? ( ( user1 >> 8 ) & 511 ) + 1 : 0 );
    if( bits > 512 )
        throw std::runtime_error( "ESP8266 SPI transfer exceeds FIFO" );
    std::array<std::uint32_t, 16> incoming{};
    auto                          out = [&]( unsigned bit )
    {
        const auto index = lsb ? bit : ( bit & ~7u ) + ( 7 - ( bit & 7 ) );
        Drive( 13, regs[0x40 / 4 + index / 32] & ( 1u << ( index & 31 ) ) ? 2 : 1 );
    };
    Drive( 14, cpol ? 2 : 1 );
    for( unsigned b = 0; b < bits; ++b )
    {
        if( !cpha )
            out( b );
        Wait( half );
        Drive( 14, cpol ? 1 : 2 );
        if( cpha )
            out( b );
        else if( Read( 12 ) )
        {
            const auto i = lsb ? b : ( b & ~7u ) + ( 7 - ( b & 7 ) );
            incoming[i / 32] |= 1u << ( i & 31 );
        }
        Wait( half );
        Drive( 14, cpol ? 2 : 1 );
        if( cpha && Read( 12 ) )
        {
            const auto i = lsb ? b : ( b & ~7u ) + ( 7 - ( b & 7 ) );
            incoming[i / 32] |= 1u << ( i & 31 );
        }
    }
    if( user & ( 1u << 28 ) )
        std::copy( incoming.begin(), incoming.end(), regs + 0x40 / 4 );
    self.spiActive = false;
}
} // namespace CIRCUITALIVE::ESP
extern "C"
{
    void ca_esp8266_fence( int input )
    {
        const auto target = CIRCUITALIVE::ESP::Target();
        if( E.tick >= std::uint64_t( target * 160000000. ) )
            CIRCUITALIVE::ESP::Engine().StallUntil( target );
        CIRCUITALIVE::ESP::Fence( input != 0 );
        if( CIRCUITALIVE::ESP::Reset8266() )
            longjmp( E.reset_jmp, 1 );
    }
    void ca_esp8266_charge_slow( unsigned cycles )
    {
        std::uint64_t remaining = std::uint64_t( cycles ) * E.tpc;
        while( remaining )
        {
            const auto limit = std::uint64_t( CIRCUITALIVE::ESP::Target() * 160000000. );
            const auto count = std::min( remaining, limit > E.tick ? limit - E.tick : 0 );
            E.tick += count;
            remaining -= count;
            if( remaining )
            {
                ca_esp8266_fence( 0 );
            }
        }
        E.cycles += cycles;
    }
    void ca_esp8266_wait_us( std::uint32_t us )
    {
        CIRCUITALIVE::ESP::Wait( us / 1000000. );
    }
    void host_service( void )
    {
        ca_esp8266_fence( 0 );
    }
    void pin_edge( int pin, int, char mode )
    {
        if( mode == 'u' )
            return;
        CIRCUITALIVE::ESP::Drive( pin, ca_esp8266_pin_drive( pin ) );
    }
    void ca_esp8266_spi( std::uint32_t* regs )
    {
        CIRCUITALIVE::ESP::Spi8266( regs );
    }
    void uart_tx_byte( int port, std::uint8_t value )
    {
        CIRCUITALIVE::ESP::Uart( port, value );
    }
    unsigned ca_esp8266_tx_pending( int port )
    {
        return CIRCUITALIVE::ESP::UartPending( port );
    }
    void ev_printf( const char*, ... )
    {
    }
    void ev_log( const char* format, ... )
    {
        char    text[2048];
        va_list args;
        va_start( args, format );
        vsnprintf( text, sizeof( text ), format, args );
        va_end( args );
        CIRCUITALIVE::ESP::Diagnostic( text );
    }
    void ev_stage( int stage )
    {
        E.stage = stage;
    }
    void ctrace_log( std::uint32_t, std::uint32_t )
    {
    }
    void mtrace_log( int, std::uint32_t, std::uint32_t )
    {
    }
    void emu_halt( const char* format, ... )
    {
        char    text[2048];
        va_list args;
        va_start( args, format );
        vsnprintf( text, sizeof( text ), format, args );
        va_end( args );
        throw std::runtime_error( text );
    }
    void emu_watchdog_reset( void )
    {
        E.reset_reason = 4;
        longjmp( E.reset_jmp, 1 );
    }
}
