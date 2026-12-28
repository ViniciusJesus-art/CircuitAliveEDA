/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "esp_engine.h"
#include "platform_runtime.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif
namespace CIRCUITALIVE::ESP
{
namespace
{
    std::string DriveFilename( const std::filesystem::path& path )
    {
        std::string result;
        for( char c : PathUtf8( path ) )
        {
            result += c;
            if( c == ',' )
                result += ',';
        }
        return result;
    }
    // The prefix/layout is QEMU 9.2's public timer ABI, pinned by our build script.
    struct TIMER
    {
        std::int64_t expire;
        void*        list;
        void ( *callback )( void* );
        void*  opaque;
        TIMER* next;
        int    attributes, scale;
    };
    struct CALLBACKS
    {
        void ( *write )( int, int );
        void ( *direction )( int, int );
        int ( *i2c )( std::uint8_t, std::uint8_t, std::uint16_t );
        std::uint8_t ( *spi )( std::uint8_t, std::uint16_t );
        void ( *uart )( std::uint8_t, std::uint8_t );
        const short* pins;
        void ( *rmt )( std::uint8_t, std::uint32_t, std::uint32_t );
    };
    class ESP32 final : public ENGINE
    {
    public:
#ifdef _WIN32
        HMODULE library = nullptr;
#else
        void* library = nullptr;
#endif
        std::filesystem::path directory, libraryPath;
        void ( *initialize )( int, char**, const char** ) = nullptr;
        void ( *mainLoop )() = nullptr;
        std::int64_t ( *clockNs )( int ) = nullptr;
        void ( *timerInit )( TIMER*, void*, int, int, int, void ( * )( void* ), void* ) = nullptr;
        void ( *timerMod )( TIMER*, std::int64_t ) = nullptr;
        void ( *clockAdvance )( std::int64_t ) = nullptr;
        void ( *clockDeadline )( std::int64_t ) = nullptr;
        void ( *clockHz )( std::uint64_t ) = nullptr;
        int ( *holdCpus )( int ) = nullptr;
        void ( *callbacks )( void* ) = nullptr;
        std::uint32_t* ( *internals )( int ) = nullptr;
        void ( *input )( unsigned, unsigned ) = nullptr;
        void ( *analog )( int, int ) = nullptr;
        std::uint32_t ( *pinDrive )( unsigned ) = nullptr;
        std::uint32_t ( *busParameter )( unsigned, unsigned, unsigned ) = nullptr;
        void ( *receive )( int, const std::uint8_t*, int ) = nullptr;
        void ( *systemReset )( char** ) = nullptr;
        std::uint32_t ( *registerValue )( unsigned, unsigned, std::uint32_t, int ) = nullptr;
        int ( *memory )( unsigned, unsigned char*, unsigned, int ) = nullptr;
        TIMER                  timer{};
        std::array<short, 41>  pinMap{};
        std::array<double, 40> voltages{};
        struct PWM
        {
            double frequency = 0, duty = 0, next = INFINITY;
            bool   high = false;
        };
        std::array<PWM, 40> pwm;
        int ( *networkInit )() = nullptr;
        int ( *flashRead )( std::int64_t,void*,int ) = nullptr;
        std::size_t flashSize=0;
        int ( *networkInput )( const std::uint8_t*, unsigned ) = nullptr;
        int ( *networkPop )( std::uint8_t*, unsigned, std::int64_t, std::int64_t* ) = nullptr;
        std::deque<std::vector<std::uint8_t>> incoming;
        bool                                  initialized = false, reset = false, running = false, held = false;
        double                                next = 0;
        double                                supply = 3.3;
        template <class T>
        T Symbol( const char* name )
        {
#ifdef _WIN32
            auto address = GetProcAddress( library, name );
#else
            auto address = dlsym( library, name );
#endif
            if( !address )
                throw std::runtime_error( "ESP32 QEMU is missing the CircuitAlive ABI: " + std::string( name ) );
            return reinterpret_cast<T>( address );
        }
        ~ESP32() override
        {
            std::error_code error;
            if( !directory.empty() )
                std::filesystem::remove_all( directory, error );
        }
        static ESP32& Self() { return static_cast<ESP32&>( Engine() ); }
        static void   Timer( void* )
        {
            auto& s = Self();
            s.UpdatePWM();
            Fence();
            s.Deadline( s.next );
        }
        static void Write( int pin, int )
        {
            if( pin > 0 && pin <= 40 )
            {
                Drive( pin - 1, Self().pinDrive( pin - 1 ) );
                Fence();
            }
        }
        void RefreshGpio( unsigned pin )
        {
            if( pwm[pin].frequency > 0 )
                return;
            for( unsigned port = 0; port < 3; ++port )
                if( UartPending( port ) && Route( "UART" + std::to_string( port ), "TX" ) == int( pin ) )
                    return;
            Drive( pin, pinDrive( pin ) );
        }
        static void Direction( int pin, int value )
        {
            if( pin < 0 )
            {
                if( value == -1 )
                    Fence( true );
                else
                {
                    Self().UpdatePWM( true );
                    for( unsigned p = 0; p < 40; ++p )
                        Self().RefreshGpio( p );
                }
                return;
            }
            if( pin > 0 && pin <= 40 )
            {
                Self().RefreshGpio( pin - 1 );
                Fence();
            }
        }
        template <class T>
        void Load( T& member, const char* name )
        {
            member = Symbol<T>( name );
        }
        void Configure( const JSON& options, const std::vector<std::uint8_t>& image ) override
        {
            const double hz = options.at( "clockHz" );
            if( hz != 80000000 && hz != 160000000 && hz != 240000000 )
                throw std::runtime_error( "ESP32 CPU clock must be 80, 160 or 240 MHz" );
            if( image.size() < 2 * 1024 * 1024 || image.size() > 16 * 1024 * 1024
                || ( image.size() & ( image.size() - 1 ) ) )
                throw std::runtime_error( "ESP32 flash capacity must be 2, 4, 8 or 16 MiB" );
            libraryPath = ExecutablePath().parent_path().parent_path() / "lib/circuitalive/esp32"
                          / std::filesystem::u8path( CIRCUITALIVE_ESP32_QEMU_LIBRARY ).filename();
            if( !std::filesystem::is_regular_file( libraryPath ) )
                libraryPath = std::filesystem::u8path( CIRCUITALIVE_ESP32_QEMU_LIBRARY );
            if( const auto* path = std::getenv( "CIRCUITALIVE_ESP32_QEMU_LIBRARY" ) )
                libraryPath = std::filesystem::u8path( path );
            if( !std::filesystem::is_regular_file( libraryPath ) )
                throw std::runtime_error(
                        "ESP32 backend is missing. Build/install it with tools/circuitalive/build_esp32_backend.py" );
#ifdef _WIN32
            library = LoadLibraryExW( libraryPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH );
#else
            library = dlopen( libraryPath.c_str(), RTLD_NOW | RTLD_LOCAL );
#endif
            if( !library )
                throw std::runtime_error( "Cannot load ESP32 QEMU backend" );
            if( Symbol<std::uint32_t ( * )()>( "ca_esp32_abi" )() != 2 )
                throw std::runtime_error( "Unsupported ESP32 backend ABI" );
            Load( initialize, "qemu_init" );
            Load( mainLoop, "qemu_main_loop" );
            Load( clockNs, "qemu_clock_get_ns" );
            Load( timerInit, "timer_init_full" );
            Load( timerMod, "timer_mod_ns" );
            Load( clockAdvance, "ca_esp32_clock_advance" );
            Load( clockDeadline, "ca_esp32_clock_deadline" );
            Load( clockHz, "ca_esp32_clock_hz" );
            Load( callbacks, "qemu_picsimlab_register_callbacks" );
            Load( internals, "qemu_picsimlab_get_internals" );
            Load( input, "ca_esp32_input" );
            Load( analog, "qemu_picsimlab_set_apin" );
            Load( pinDrive, "ca_esp32_pin_drive" );
            Load( receive, "qemu_picsimlab_uart_receive" );
            Load( systemReset, "qmp_system_reset" );
            Load( registerValue, "ca_esp32_register" );
            Load( memory, "ca_esp32_memory" );
            Load( busParameter, "ca_esp32_bus_parameter" );
            Load( holdCpus, "ca_esp32_hold" );
            Load( networkInit, "ca_esp32_network_init" );
            Load( flashRead, "qemu_picsimlab_flash_dump" );
            flashSize=image.size();
            Load( networkInput, "ca_esp32_network_input" );
            Load( networkPop, "ca_esp32_network_pop" );
#ifdef _WIN32
            const auto pid = GetCurrentProcessId();
#else
            const auto pid = getpid();
#endif
            directory = std::filesystem::temp_directory_path()
                        / std::filesystem::path( "circuitalive-esp32-" + std::to_string( pid ) );
            if( !std::filesystem::create_directory( directory ) )
                throw std::runtime_error( "ESP32 private image directory already exists" );
            const auto    flash = directory / "flash.bin";
            std::ofstream stream( flash, std::ios::binary );
            stream.write( reinterpret_cast<const char*>( image.data() ), image.size() );
            stream.close();
            if( !stream )
                throw std::runtime_error( "Cannot create ESP32 private flash" );
            std::uint64_t hash = 14695981039346656037ULL;
            for( unsigned char c : options.value( "id", std::string( "esp32" ) ) )
            {
                hash ^= c;
                hash *= 1099511628211ULL;
            }
            std::array<std::uint8_t, 6> mac{ 2,
                                             std::uint8_t( hash >> 32 ),
                                             std::uint8_t( hash >> 24 ),
                                             std::uint8_t( hash >> 16 ),
                                             std::uint8_t( hash >> 8 ),
                                             std::uint8_t( hash ) };
            std::uint8_t                crc = 0;
            for( auto byte : mac )
            {
                crc ^= byte;
                for( unsigned bit = 0; bit < 8; ++bit )
                    crc = ( crc >> 1 ) ^ ( ( crc & 1 ) ? 0x8c : 0 );
            }
            std::array<char, 124> efuse{};
            efuse[13] = char( 0x80 );
            efuse[22] = 0x10;
            for( unsigned i = 0; i < 6; ++i )
                efuse[4 + i] = mac[5 - i];
            efuse[10] = crc;
            const auto    efusePath = directory / "efuse.bin";
            std::ofstream efuseFile( efusePath, std::ios::binary );
            efuseFile.write( efuse.data(), efuse.size() );
            efuseFile.close();
            if( !efuseFile )
                throw std::runtime_error( "Cannot create ESP32 private eFuse" );
            pinMap[0] = 40;
            for( unsigned p = 1; p <= 40; ++p )
                pinMap[p] = p - 1;
            CALLBACKS cb{ Write,
                          Direction,
                          []( std::uint8_t id, std::uint8_t address, std::uint16_t event )
                          {
                              return I2c( id, address, event );
                          },
                          []( std::uint8_t id, std::uint16_t event )
                          {
                              return std::uint8_t( Spi( id, event ) );
                          },
                          []( std::uint8_t id, std::uint8_t byte )
                          {
                              Uart( id, byte );
                          },
                          pinMap.data(),
                          []( std::uint8_t ch, std::uint32_t cfg, std::uint32_t value )
                          {
                              Rmt( ch, cfg, value );
                          } };
            callbacks( &cb );
            auto bios = libraryPath.parent_path().parent_path() / "share";
            if( !std::filesystem::is_regular_file( bios / "esp32-v3-rom.bin" ) )
                bios = ExecutablePath().parent_path().parent_path() / "share/circuitalive/esp32";
            std::vector<std::string> args{ "circuitalive-esp32",
                                           "-M",
                                           "esp32-picsimlab",
                                           "-accel",
                                           "tcg,thread=single",
                                           "-icount",
                                           "shift=0,sleep=off",
                                           "-display",
                                           "none",
                                           "-monitor",
                                           "none",
                                           "-serial",
                                           "null",
                                           "-L",
                                           PathUtf8( bios ),
                                           "-drive",
                                           "file=" + DriveFilename( flash ) + ",if=mtd,format=raw",
                                           "-drive",
                                           "file=" + DriveFilename( efusePath ) + ",if=none,format=raw,id=efuse",
                                           "-global",
                                           "driver=nvram.esp32.efuse,property=drive,value=efuse",
                                           "-nic",
                                           "hubport,model=esp32_wifi,id=ca,hubid=0" };
            std::vector<char*>       argv;
            for( auto& arg : args )
                argv.push_back( arg.data() );
            argv.push_back( nullptr );
            initialize( args.size(), argv.data(), nullptr );
            initialized = true;
            clockHz( std::uint64_t( hz ) );
            if( networkInit() )
                throw std::runtime_error( "Cannot attach the ESP32 in-memory network backend" );
            timerInit( &timer, nullptr, 1, 1, 0, Timer, this );
        }
        double Now() const override { return initialized ? double( clockNs( 1 ) ) / 1e9 : 0; }
        void   Deadline( double time ) override
        {
            next = time;
            if( !initialized )
                return;
            for( const auto& wave : pwm )
                time = std::min( time, wave.next );
            const auto deadline=std::max( clockNs( 1 ) + 1, std::int64_t( std::ceil( time * 1e9 - 1e-6 ) ) );
            clockDeadline(deadline);
            timerMod( &timer, deadline );
        }
        void Inputs( const std::array<double, 40>& values, double vcc ) override
        {
            voltages = values;
            supply = vcc;
            if( !initialized )
                return;
            for( unsigned p = 0; p < 40; ++p )
                input( p, values[p] >= vcc * .5 );
            DeliverNetwork();
            static const unsigned adcPins[] = { 36, 37, 38, 39, 32, 33, 34, 35, 4, 0, 2, 15, 13, 12, 14, 27, 25, 26 };
            for( unsigned c = 0; c < 18; ++c )
                analog( c, int( std::clamp( values[adcPins[c]] / 3.3, 0., 1. ) * 4095 ) );
        }
        void Reset( bool ) override
        {
            if( initialized )
            {
                *internals( 0 ) = voltages[0] >= supply * .5 ? 0x12 : 0x0f;
                systemReset( nullptr );
                reset = false;
            }
            else
                reset = true;
        }
        void Run() override
        {
            running = true;
            if( reset )
            {
                reset = false;
                systemReset( nullptr );
            }
            mainLoop();
        }
        void Hold( bool value ) override
        {
            if( !running )
                return;
            if( value && !held )
                held = holdCpus( 1 );
            else if( !value && held )
            {
                held = false;
                holdCpus( 0 );
            }
        }
        void     StallUntil( double time ) override { clockAdvance( std::int64_t( std::ceil( time * 1e9 - 1e-6 ) ) ); }
        unsigned Baud( unsigned port ) const override
        {
            if( port >= 3 || !initialized )
                return 0;
            return *internals( 7 + port );
        }
        int Route( const std::string& name, const std::string& role ) const override
        {
            if( !initialized )
                return -1;
            int  signal = -1;
            bool inbound = false;
            if( name.starts_with( "UART" ) )
            {
                const auto n = unsigned( name.back() - '0' );
                if( n > 2 )
                    return -1;
                signal = n == 0 ? 14 : n == 1 ? 17 : 198;
                inbound = role == "RX";
            }
            if( name.starts_with( "I2C" ) )
            {
                const auto n = unsigned( name.back() - '0' );
                signal = ( n ? 95 : 29 ) + ( role == "SDA" );
            }
            if( name.starts_with( "SPI" ) )
            {
                const auto n = unsigned( name.back() - '0' );
                const int  base = n ? 63 : 8;
                signal = base + ( role == "MOSI" ? 2 : role == "MISO" ? 1 : 0 );
                inbound = role == "MISO";
                if( role.starts_with( "CS" ) )
                {
                    const unsigned slot = role.back() - '0';
                    signal = n ? 68 + slot : slot == 0 ? 11 : 60 + slot;
                }
            }
            if( name.starts_with( "RMT" ) )
                signal = 87 + unsigned( name.back() - '0' );
            if( signal < 0 )
                return -1;
            if( inbound )
            {
                const auto selected = internals( 1 )[signal];
                if( ( selected & 0x80 ) && ( selected & 63 ) < 40 )
                    return int( selected & 63 );
            }
            else
            {
                const auto* selection = internals( 2 );
                for( unsigned p = 0; p < 34; ++p )
                    if( ( selection[p] & 511 ) == unsigned( signal ) )
                        return p;
            }
            // IO_MUX bypasses the matrix on the native UART and HSPI/VSPI pads.
            if( name == "UART0" )
                return role == "TX" ? 1 : 3;
            if( name == "UART1" )
                return role == "TX" ? 10 : 9;
            if( name == "UART2" )
                return role == "TX" ? 17 : 16;
            if( name == "SPI0" )
                return role == "SCK" ? 14 : role == "MOSI" ? 13 : role == "MISO" ? 12 : role == "CS0" ? 15 : -1;
            if( name == "SPI1" )
                return role == "SCK" ? 18 : role == "MOSI" ? 23 : role == "MISO" ? 19 : role == "CS0" ? 5 : -1;
            return -1;
        }
        unsigned BusParameter( bool spi, unsigned bus, unsigned field ) const override
        {
            return busParameter( spi, bus, field );
        }
        void Receive( unsigned port, std::uint8_t byte ) override
        {
            if( port < 3 )
                receive( port, &byte, 1 );
        }
        void UpdatePWM( bool configuration = false )
        {
            const double now = Now();
            if( configuration )
            {
                const auto *out = internals( 2 ), *channel = internals( 4 ), *frequency = internals( 5 );
                const auto* duty = reinterpret_cast<float*>( internals( 6 ) );
                for( unsigned p = 0; p < 34; ++p )
                {
                    const auto signal = out[p] & 511;
                    auto&      wave = pwm[p];
                    if( signal < 71 || signal > 86 )
                    {
                        wave = PWM{};
                        continue;
                    }
                    const auto   ch = signal - 71, timerIndex = ( channel[ch] & 3 ) + ( ch >= 8 ? 4 : 0 );
                    const double f = frequency[timerIndex], d = std::clamp( double( duty[ch] ), 0., 100. ) / 100.;
                    if( wave.frequency != f || wave.duty != d )
                    {
                        wave.frequency = f;
                        wave.duty = d;
                        wave.high = d > 0;
                        wave.next = f > 0 && d > 0 && d < 1 ? now + d / f : INFINITY;
                        Drive( p, wave.high ? 2 : 1 );
                    }
                }
            }
            for( unsigned p = 0; p < 34; ++p )
            {
                auto& wave = pwm[p];
                if( wave.next <= now + 1e-15 )
                {
                    wave.high = !wave.high;
                    Drive( p, wave.high ? 2 : 1 );
                    wave.next += ( wave.high ? wave.duty : 1 - wave.duty ) / wave.frequency;
                }
            }
        }
        void DeliverNetwork()
        {
            if( !Powered() )
            {
                incoming.clear();
                return;
            }
            if( Now() > AcceptedTime() + 1e-15 )
                return;
            while( !incoming.empty() )
            {
                const auto& frame = incoming.front();
                const int   accepted = networkInput( frame.data(), frame.size() );
                if( accepted < 0 )
                    throw std::runtime_error( "ESP32 rejected a network frame" );
                if( !accepted )
                    break;
                incoming.pop_front();
            }
        }
        JSON Network( const JSON& frames, bool connected ) override
        {
            connected = connected && Powered();
            if( !frames.is_array() || frames.size() > 32 )
                throw std::runtime_error( "Invalid ESP32 network batch" );
            for( const auto& frame : frames )
            {
                auto bytes = frame.get<std::vector<std::uint8_t>>();
                if( bytes.size() < 14 || bytes.size() > 1518 )
                    throw std::runtime_error( "Invalid ESP32 Ethernet frame" );
                if( !connected )
                    continue;
                if( incoming.size() >= 32 )
                    throw std::runtime_error( "ESP32 receive queue overflow" );
                incoming.push_back( std::move( bytes ) );
            }
            if( connected )
                DeliverNetwork();
            else
                incoming.clear();
            JSON                           result = JSON::array();
            std::array<std::uint8_t, 1518> data{};
            while( result.size() < 32 )
            {
                std::int64_t at = 0;
                const auto   size = networkPop( data.data(), data.size(),
                                                std::int64_t( std::floor( AcceptedTime() * 1e9 + .000001 ) ), &at );
                if( size < 0 )
                    throw std::runtime_error( "ESP32 network output queue overflow or invalid frame" );
                if( !size )
                    break;
                if( connected )
                    result.push_back( { { "at", double( at ) / 1e9 },
                                        { "bytes", std::vector<std::uint8_t>( data.begin(), data.begin() + size ) } } );
            }
            if( !connected )
                incoming.clear();
            return result;
        }
        std::vector<std::uint8_t> Flash() override
        {
            std::vector<std::uint8_t> result(flashSize);
            if(flashRead(0,result.data(),int(result.size()))<0)
                throw std::runtime_error("Cannot read virtual ESP32 flash");
            return result;
        }
        JSON Debug( const JSON& command ) override
        {
            const auto op = command.value( "operation", "" );
            const auto core = command.value( "core", 0u );
            if( core > 1 )
                throw std::runtime_error( "Invalid ESP32 core" );
            if( op == "status" )
                return { { "pc", registerValue( core, 16, 0, 0 ) },
                         { "halted", false },
                         { "architecture", "xtensa:lx6" },
                         { "cores", 2 } };
            if( op == "registers" )
            {
                JSON registers = JSON::array();
                for( unsigned i = 0; i < 21; ++i )
                    registers.push_back( registerValue( core, i, 0, 0 ) );
                return { { "registers", registers } };
            }
            if( op == "readMemory" )
            {
                const auto address = command.at( "address" ).get<unsigned>(),
                           length = command.at( "length" ).get<unsigned>();
                if( length > 16384 )
                    throw std::runtime_error( "ESP debug read exceeds its bound" );
                std::vector<std::uint8_t> bytes( length );
                if( memory( address, bytes.data(), length, 0 ) )
                    throw std::runtime_error( "ESP debug memory is unmapped" );
                return { { "bytes", bytes } };
            }
            throw std::runtime_error( "Unsupported ESP32 debug operation" );
        }
    };
} // namespace
std::unique_ptr<ENGINE> Create32()
{
    return std::make_unique<ESP32>();
}
} // namespace CIRCUITALIVE::ESP
