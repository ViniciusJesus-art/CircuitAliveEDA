/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "esp_engine.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <limits>
#include <map>
#include <stdexcept>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif
namespace CIRCUITALIVE::ESP
{
namespace
{
    constexpr std::size_t   MAX_FRAME = 40 * 1024 * 1024;
    std::unique_ptr<ENGINE> engine;
    FILE*                   replyFile = nullptr;
    JSON                    configuration, events = JSON::array();
    std::array<double, 40>  voltage{};
    std::array<int, 40>     modes{};
    std::array<double, 40>  levels{};
    double                  frontier = 0, target = 0, volts = 3.3;
    bool                    active = false, applying = false, powered = false, resetHeld = true, dirty = false;
    bool                    inputsHeld = false;
    bool                    networkConnected = false;
    std::string             diagnostic;
    struct UART
    {
        std::deque<std::uint8_t> tx;
        unsigned                 bit = 0;
        double                   next = INFINITY;
        int                      pin = -1;
        unsigned                 baud = 115200;
        bool                     receiving = false;
        unsigned                 rxBit = 0, rx = 0;
        double                   sample = INFINITY;
        bool                     last = true;
    };
    std::array<UART, 3> uart;
    std::array<bool, 2> i2cReadAck{};
    void                Send( const JSON& value )
    {
        const auto text = value.dump();
        if( text.size() > MAX_FRAME )
            throw std::runtime_error( "ESP response exceeds its bound" );
        if( std::fwrite( text.data(), 1, text.size(), replyFile ) != text.size() || std::fputc( '\n', replyFile ) == EOF
            || std::fflush( replyFile ) )
            std::exit( 0 );
    }
    JSON ReadRequest()
    {
        std::string line;
        for( ;; )
        {
            const int c = std::getchar();
            if( c == EOF )
                std::exit( 0 );
            if( c == '\n' )
                break;
            if( line.size() >= MAX_FRAME )
                throw std::runtime_error( "ESP request exceeds its bound" );
            line += char( c );
        }
        return JSON::parse( line );
    }
    void Apply( const JSON& request )
    {
        applying = true;
        if( !request.at( "inputs" ).is_array() || request.at( "inputs" ).size() > 64 )
            throw std::runtime_error( "Invalid ESP input snapshot" );
        double ground = 0;
        for( const auto& input : request.at( "inputs" ) )
            if( input.at( "pin" ) == "GND" )
                ground = input.at( "voltage" ).get<double>();
        for( const auto& input : request.at( "inputs" ) )
        {
            const auto pin = input.at( "pin" ).get<std::string>();
            const auto v = input.at( "voltage" ).get<double>() - ground;
            if( !std::isfinite( v ) )
                throw std::runtime_error( "Invalid ESP pin voltage" );
            if( pin == "VCC" )
                volts = v;
            else if( pin == "ADC0" )
                voltage[39] = v;
            else if( pin.starts_with( "GPIO" ) )
            {
                std::size_t used = 0;
                const auto  n = std::stoul( pin.substr( 4 ), &used );
                if( n >= 40 || used != pin.size() - 4 )
                    throw std::runtime_error( "Invalid ESP GPIO" );
                voltage[n] = v;
            }
        }
        bool enabled = true, released = true;
        for( const auto& input : request.at( "inputs" ) )
        {
            const auto   pin = input.at( "pin" ).get<std::string>();
            const double v = input.at( "voltage" ).get<double>() - ground;
            if( pin == "EN" )
                enabled = v >= volts * .6;
            if( pin == "RESET" )
                released = v >= volts * .6;
        }
        bool supply =
                volts >= configuration.value( "supplyMin", 3. ) && volts <= configuration.value( "supplyMax", 3.6 );
        for( const auto& rail : configuration.value( "extraSupplies", JSON::array() ) )
        {
            const auto found = std::find_if( request.at( "inputs" ).begin(), request.at( "inputs" ).end(),
                                             [&]( const auto& item )
                                             {
                                                 return item.at( "pin" ) == rail;
                                             } );
            supply &=
                    found != request.at( "inputs" ).end()
                    && found->at( "voltage" ).template get<double>() - ground >= configuration.value( "supplyMin", 3. )
                    && found->at( "voltage" ).template get<double>() - ground
                               <= configuration.value( "supplyMax", 3.6 );
        }
        const bool running = supply && enabled && released;
        const bool reset = running && ( !powered || resetHeld );
        powered = supply;
        resetHeld = !enabled || !released;
        engine->Inputs( voltage, volts );
        if( reset )
        {
            for( auto& u : uart )
                u = UART{};
            i2cReadAck.fill( false );
            engine->Reset( !supply );
        }
        if( !running )
            for( unsigned p = 0; p < 40; ++p )
                Drive( p, 0 );
        applying = false;
    }
    void Finish()
    {
        const double now = std::clamp( engine->Now(), frontier, target );
        frontier = now;
        JSON visible = JSON::array(), pending = JSON::array();
        for( auto& event : events )
            ( event.at( "time" ).get<double>() <= frontier + 1e-15 ? visible : pending )
                    .push_back( std::move( event ) );
        std::stable_sort( visible.begin(), visible.end(),
                          []( const auto& a, const auto& b )
                          {
                              return a.at( "time" ).template get<double>() < b.at( "time" ).template get<double>();
                          } );
        JSON result{ { "time", frontier }, { "events", std::move( visible ) }, { "needsInputs", true } };
        // Return transmitted packets with the existing execution reply. The
        // JS adapter retains them until the common network frontier; an empty
        // network poll then needs no second process round trip.
        if( networkConnected )
            result["network"] = engine->Network( JSON::array(), true );
        if( !diagnostic.empty() )
            result["diagnostic"] = diagnostic;
        events = std::move( pending );
        dirty = !events.empty();
        active = false;
        Send( result );
    }
    double SerialDeadline();
    void Serial();
    void Serve( bool finish ) try
    {
        if( finish && std::clamp( engine->Now(), frontier, target ) <= frontier )
            return;
        engine->Hold( true );
        if( finish )
            Finish();
        for( ;; )
        {
            const auto request = ReadRequest();
            const auto op = request.value( "op", "" );
            if( op == "advance" )
            {
                const double next = request.at( "time" );
                if( !std::isfinite( next ) || next <= frontier || next - frontier > .0010000001 )
                    throw std::runtime_error( "ESP time grant must be monotonic and at most 1 ms: "
                        +JSON{{"frontier",frontier},{"next",next}}.dump() );
                target = next;
                inputsHeld = request.value( "inputsHeld", false );
                // QEMU can retire the final instruction of a timer interval a few
                // ns after its deadline. Keep its outputs private and catch the
                // circuit up before allowing it to observe any new input. No real
                // I/O or future pin state is published through this private tail.
                if( engine->Now() > frontier + 1e-15 )
                {
                    Finish();
                    continue;
                }
                Apply( request );
                // UART RX observes asynchronous pad edges at the accepted
                // input frontier, even while the guest CPU is in WAITI.
                Serial();
                engine->Deadline( std::min(target,SerialDeadline()) );
                active = true;
                if( !powered || resetHeld )
                {
                    engine->StallUntil( target );
                    frontier = target;
                    Send( { { "time", frontier }, { "events", std::move( events ) }, { "needsInputs", true } } );
                    events = JSON::array();
                    active = false;
                    continue;
                }
                engine->Hold( false );
                return;
            }
            if( op == "network" )
            {
                networkConnected = request.value( "connected", false );
                Send( engine->Network( request.value( "frames", JSON::array() ),
                                       networkConnected ) );
                continue;
            }
            if( op == "debug" )
            {
                Send( engine->Debug( request.at( "request" ) ) );
                continue;
            }
            if(op=="flash")
            {
                const auto bytes=engine->Flash();
                const char* digits="0123456789abcdef";std::string hex;hex.reserve(bytes.size()*2);
                for(auto b:bytes){hex+=digits[b>>4];hex+=digits[b&15];}
                Send({{"flash",std::move(hex)}});continue;
            }
            if( op == "quit" )
                std::exit( 0 );
            throw std::runtime_error( "Unknown ESP worker operation" );
        }
    }
    catch( const std::exception& error )
    {
        // QEMU can call a fence from its vCPU thread. Return a protocol error
        // here instead of unwinding a C callback into std::terminate().
        Send( { { "error", error.what() } } );
        std::exit( 1 );
    }
    double SerialDeadline()
    {
        double result = INFINITY;
        for( const auto& u : uart )
            result = std::min( { result, u.next, u.sample } );
        return result;
    }
    void Serial()
    {
        const double now = engine->Now();
        for( unsigned n = 0; n < uart.size(); ++n )
        {
            auto& u = uart[n];
            if( !u.tx.empty() && u.next <= now + 1e-15 )
            {
                const auto b = u.tx.front();
                const bool level = u.bit == 0 ? false : u.bit >= 9 ? true : ( ( b >> ( u.bit - 1 ) ) & 1 );
                if( u.pin >= 0 )
                    Drive( u.pin, level ? 2 : 1 );
                if( ++u.bit == 10 )
                {
                    u.tx.pop_front();
                    u.bit = 0;
                    u.next = u.tx.empty() ? INFINITY : u.next;
                }
                if( !u.tx.empty() )
                    u.next += 1. / u.baud;
            }
            const int  pin = engine->Route( "UART" + std::to_string( n ), "RX" );
            const bool high = pin < 0 || voltage[pin] >= volts * .5;
            if( !u.receiving && u.last && !high )
            {
                const auto baud = engine->Baud( n );
                if( baud )
                {
                    u.receiving = true;
                    u.rxBit = 0;
                    u.rx = 0;
                    u.baud = baud;
                    u.sample = now + 1.5 / baud;
                }
            }
            u.last = high;
            if( u.receiving && u.sample <= now + 1e-15 )
            {
                if( u.rxBit < 8 )
                {
                    if( high )
                        u.rx |= 1u << u.rxBit;
                    ++u.rxBit;
                    u.sample += 1. / u.baud;
                }
                else
                {
                    u.receiving = false;
                    u.sample = INFINITY;
                    if( high )
                    {
                        if(std::getenv("CIRCUITALIVE_ESP_TRACE_UART"))std::fprintf(stderr,"[RX%u:%02x]",n,u.rx);
                        engine->Receive( n, std::uint8_t( u.rx ) );
                    }
                }
            }
        }
    }
} // namespace
ENGINE& Engine()
{
    return *engine;
}
double Target()
{
    return target;
}
double AcceptedTime()
{
    return frontier;
}
bool Powered()
{
    return powered && !resetHeld;
}
void Diagnostic( const std::string& s )
{
    diagnostic = s.substr( 0, 2048 );
}
void Drive( unsigned pin, unsigned mode, double level )
{
    if( pin >= 40 || mode > 5 )
        throw std::runtime_error( "Invalid ESP output" );
    if( modes[pin] == int( mode ) && levels[pin] == level )
        return;
    modes[pin] = mode;
    levels[pin] = level;
    if( events.size() >= 100000 )
        throw std::runtime_error( "ESP pin transition queue overflow" );
    JSON event{ { "pin", "GPIO" + std::to_string( pin ) },
                { "drive", mode },
                { "time", std::max( frontier, engine ? engine->Now() : 0. ) } };
    if( mode == 5 )
        event["level"] = level;
    events.push_back( std::move( event ) );
    dirty = true;
}
bool Read( int pin )
{
    Fence( true );
    return pin >= 0 && pin < 40 && voltage[pin] >= volts * .5;
}
void Fence( bool input )
{
    if( !active || applying )
        return;
    Serial();
    // A topology/solver grant certifies that external inputs cannot change
    // until this deadline. Output changes still yield for analog feedback;
    // reads of the same held snapshot need no extra process round trip.
    if( ( ( input && !inputsHeld ) || dirty || engine->Now() >= target - 1e-15 )
        && engine->Now() > frontier + 1e-15 )
        Serve( true );
    engine->Deadline( std::min( target, SerialDeadline() ) );
}
void Wait( double seconds )
{
    Fence();
    const double end = engine->Now() + seconds;
    while( engine->Now() < end - 1e-15 )
    {
        const double next = std::min( { end, target, SerialDeadline() } );
        engine->StallUntil( next );
        Fence();
        if( engine->Now() >= target - 1e-15 )
            Serve( true );
    }
}
void Uart( unsigned port, std::uint8_t value )
{
    if( std::getenv( "CIRCUITALIVE_ESP_TRACE_UART" ) && port == 0 )
    {
        std::fputc( value, stderr );
        std::fflush( stderr );
    }
    if( port >= uart.size() )
        return;
    auto& u = uart[port];
    while( u.tx.size() >= 128 )
        Wait( 1. / std::max( 1u, u.baud ) );
    u.pin = engine->Route( "UART" + std::to_string( port ), "TX" );
    u.baud = engine->Baud( port );
    if( !u.baud || u.pin < 0 )
        return;
    const bool start = u.tx.empty();
    u.tx.push_back( value );
    if( start )
    {
        u.bit = 0;
        u.next = engine->Now();
        Serial();
    }
    Fence();
}
unsigned UartPending( unsigned port )
{
    return port < uart.size() ? uart[port].tx.size() : 0;
}
// Synchronous peripheral callbacks stall the CPU while the external bus is
// clocked. Every sampling edge yields to the circuit, including ACK/NACK and
// clock stretching; there is no synthetic successful reply for an absent peer.
int I2c( unsigned bus, unsigned address, unsigned event )
{
    const auto name = "I2C" + std::to_string( bus );
    const int  sda = engine->Route( name, "SDA" ), scl = engine->Route( name, "SCL" );
    if( sda < 0 || scl < 0 )
        return event == 6 ? 255 : 1;
    const double half =
            std::max( 1u, engine->BusParameter( false, bus, 0 ) + engine->BusParameter( false, bus, 1 ) ) / 160000000.;
    auto set = [&]( int pin, bool high )
    {
        Drive( pin, high ? 0 : 1 );
        Fence();
    };
    auto clock = [&]( bool high )
    {
        set( scl, high );
        Wait( half );
        if( high )
        {
            const auto until = engine->Now() + .025;
            while( !Read( scl ) )
            {
                if( engine->Now() >= until )
                    throw std::runtime_error( "ESP I2C clock stretch timeout" );
                Wait( half );
            }
        }
    };
    if( bus >= i2cReadAck.size() )
        return 1;
    if( i2cReadAck[bus] )
    {
        set( sda, event == 4 );
        clock( true );
        clock( false );
        set( sda, true );
        i2cReadAck[bus] = false;
        if( event == 4 )
            return 0;
    }
    auto write = [&]( unsigned byte )
    {
        for( unsigned b = 0; b < 8; ++b )
        {
            set( sda, byte & ( 0x80 >> b ) );
            clock( true );
            clock( false );
        }
        set( sda, true );
        clock( true );
        const bool nack = Read( sda );
        clock( false );
        return nack ? 1 : 0;
    };
    if( event <= 2 )
    {
        set( sda, true );
        clock( true );
        set( sda, false );
        clock( false );
        return write( ( address << 1 ) | ( event == 0 ) );
    }
    if( event == 3 )
    {
        set( sda, false );
        clock( true );
        set( sda, true );
        return 0;
    }
    if( event == 4 )
    {
        set( sda, true );
        clock( true );
        clock( false );
        return 0;
    }
    if( ( event & 255 ) == 5 )
        return write( event >> 8 );
    if( ( event & 255 ) == 6 )
    {
        unsigned value = 0;
        set( sda, true );
        for( unsigned b = 0; b < 8; ++b )
        {
            clock( true );
            value = ( value << 1 ) | Read( sda );
            clock( false );
        }
        i2cReadAck[bus] = true;
        return value;
    }
    return 1;
}
unsigned Spi( unsigned bus, unsigned event )
{
    const auto name = "SPI" + std::to_string( bus );
    const int  clock = engine->Route( name, "SCK" ), mosi = engine->Route( name, "MOSI" ),
               miso = engine->Route( name, "MISO" );
    if( event & 1 )
    {
        const auto slot = ( event >> 9 ) & 3;
        const int  cs = engine->Route( name, "CS" + std::to_string( slot ) );
        if( cs >= 0 )
            Drive( cs, event & 0x100 ? 2 : 1 );
        Fence();
        return 0;
    }
    if( clock < 0 || mosi < 0 )
        return 255;
    unsigned       value = 0;
    const unsigned tx = event >> 8;
    const auto     divider = engine->BusParameter( true, bus, 0 ), user = engine->BusParameter( true, bus, 1 ),
                   pin = engine->BusParameter( true, bus, 2 ), ctrl = engine->BusParameter( true, bus, 3 );
    const bool     cpol = pin & ( 1u << 29 ), cpha = ( ( user >> 7 ) & 1 ) ^ cpol, lsb = ctrl & ( 1u << 26 );
    const double   half = divider & ( 1u << 31 ) ? 1. / 160000000.
                                                 : double( ( ( divider >> 18 ) & 8191 ) + 1 )
                                                           * ( ( ( divider >> 12 ) & 63 ) + 1 ) / 160000000.;
    auto           output = [&]( unsigned b )
    {
        Drive( mosi, tx & ( 1u << ( lsb ? b : 7 - b ) ) ? 2 : 1 );
    };
    auto sample = [&]( unsigned b )
    {
        if( Read( miso ) )
            value |= 1u << ( lsb ? b : 7 - b );
    };
    Drive( clock, cpol ? 2 : 1 );
    for( unsigned b = 0; b < 8; ++b )
    {
        if( !cpha )
            output( b );
        Wait( half );
        Drive( clock, cpol ? 1 : 2 );
        if( cpha )
            output( b );
        else
            sample( b );
        Wait( half );
        Drive( clock, cpol ? 2 : 1 );
        if( cpha )
            sample( b );
    }
    return value;
}
void Rmt( unsigned channel, std::uint32_t config, std::uint32_t value )
{
    const int pin = engine->Route( "RMT" + std::to_string( channel ), "TX" );
    if( pin < 0 )
        return;
    const double tick = std::max( 1u, config & 255 ) / 80000000.;
    Drive( pin, value & 0x8000 ? 2 : 1 );
    Wait( ( value & 0x7fff ) * tick );
    Drive( pin, value & 0x80000000 ? 2 : 1 );
    Wait( ( ( value >> 16 ) & 0x7fff ) * tick );
}
int Main()
{
#ifdef _WIN32
    _setmode( _fileno( stdin ), _O_BINARY );
    _setmode( _fileno( stdout ), _O_BINARY );
    replyFile = _fdopen( _dup( _fileno( stdout ) ), "wb" );
    _dup2( _fileno( stderr ), _fileno( stdout ) );
#else
    replyFile = fdopen( dup( fileno( stdout ) ), "w" );
    dup2( fileno( stderr ), fileno( stdout ) );
#endif
    if( !replyFile )
        return 1;
    try
    {
        const auto config = ReadRequest();
        if( config.value( "op", "" ) != "configure" )
            throw std::runtime_error( "Configure the ESP before running it" );
        const auto chip = config.at( "device" ).get<std::string>();
        configuration = config.value( "options", JSON::object() );
        const auto hex = config.at( "firmware" ).get<std::string>();
        if( hex.empty() || hex.size() > 32 * 1024 * 1024 || hex.size() % 2 )
            throw std::runtime_error( "Invalid ESP flash image size" );
        auto digit = []( char c ) -> unsigned
        {
            if( c >= '0' && c <= '9' )
                return c - '0';
            if( c >= 'a' && c <= 'f' )
                return c - 'a' + 10;
            throw std::runtime_error( "Invalid ESP flash image encoding" );
        };
        std::vector<std::uint8_t> flash( hex.size() / 2 );
        for( std::size_t i = 0; i < flash.size(); ++i )
            flash[i] = ( digit( hex[i * 2] ) << 4 ) | digit( hex[i * 2 + 1] );
        engine = chip == "esp8266" ? Create8266() : chip == "esp32" ? Create32() : nullptr;
        if( !engine )
            throw std::runtime_error( "Unsupported ESP chip" );
        configuration["clockHz"] = config.at( "clockHz" );
        configuration["id"] = config.value( "id", "" );
        engine->Configure( configuration, flash );
        Send( { { "version", 1 }, { "device", chip } } );
        Serve( false );
        engine->Run();
        throw std::runtime_error( "ESP engine stopped unexpectedly" );
    }
    catch( const std::exception& error )
    {
        Send( { { "error", error.what() } } );
        return 1;
    }
}
} // namespace CIRCUITALIVE::ESP
int main()
{
    return CIRCUITALIVE::ESP::Main();
}
