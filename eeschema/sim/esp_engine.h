/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <nlohmann/json.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
namespace CIRCUITALIVE::ESP
{
using JSON = nlohmann::json;
class ENGINE
{
public:
    virtual ~ENGINE() = default;
    virtual void     Configure( const JSON&, const std::vector<std::uint8_t>& ) = 0;
    virtual void     Run() = 0;
    virtual double   Now() const = 0;
    virtual void     Deadline( double ) = 0;
    virtual void     Inputs( const std::array<double, 40>&, double ) = 0;
    virtual void     Reset( bool ) = 0;
    virtual JSON     Debug( const JSON& ) = 0;
    virtual JSON     Network( const JSON&, bool ) = 0;
    virtual std::vector<std::uint8_t> Flash() = 0;
    virtual unsigned Baud( unsigned ) const = 0;
    virtual int      Route( const std::string&, const std::string& ) const = 0;
    virtual unsigned BusParameter( bool, unsigned, unsigned ) const { return 0; }
    virtual void     Receive( unsigned, std::uint8_t ) = 0;
    virtual void     StallUntil( double ) = 0;
    virtual void     Hold( bool ) {}
};
std::unique_ptr<ENGINE> Create8266();
std::unique_ptr<ENGINE> Create32();
// Engine callbacks never touch the OS network. Yield before an electrical
// observation or after an output; the child stack remains suspended until
// the solver grants another accepted input snapshot.
void     Fence( bool input = false );
void     Drive( unsigned pin, unsigned mode, double level = 0 );
bool     Read( int pin );
void     Wait( double seconds );
void     Uart( unsigned port, std::uint8_t byte );
unsigned UartPending( unsigned port );
int      I2c( unsigned bus, unsigned address, unsigned event );
unsigned Spi( unsigned bus, unsigned event );
void     Rmt( unsigned channel, std::uint32_t config, std::uint32_t value );
ENGINE&  Engine();
double   Target();
double   AcceptedTime();
bool     Powered();
void     Diagnostic( const std::string& );
} // namespace CIRCUITALIVE::ESP
