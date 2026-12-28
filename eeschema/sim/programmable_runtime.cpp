/*
 * CircuitAliveEDA programmable device runtime.
 * Copyright (C) 2026 CircuitAliveEDA contributors.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "programmable_runtime.h"
#include "arduino_board.h"
#include "avr_accelerator.h"
#include "cortex_accelerator.h"
#include "esp_accelerator.h"
#include "esp_virtual_network.h"

#include <quickjs.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <exception>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <unordered_map>

namespace CIRCUITALIVE
{
namespace
{
using JSON = nlohmann::json;
constexpr std::size_t MAX_SOURCE = 4 * 1024 * 1024;
constexpr std::size_t MAX_EVENTS = 100000;
constexpr int MAX_INTERRUPTS = 5000;

// A bounded executor, shared by the contexts of one simulation. The caller
// participates; no task, thread or future is allocated per instruction/sample.
class EXECUTOR
{
public:
    explicit EXECUTOR( unsigned count )
    {
        try
        {
            for( unsigned i = 0; i < count; ++i )
                m_threads.emplace_back( [this]
                {
                    std::size_t generation = 0;
                    std::unique_lock lock( m_mutex );
                    for( ;; )
                    {
                        m_wake.wait( lock, [&] { return m_quit || generation != m_generation; } );
                        if( m_quit ) return;
                        generation = m_generation;
                        lock.unlock();
                        Drain();
                        lock.lock();
                        if( --m_active == 0 ) m_done.notify_one();
                    }
                } );
        }
        catch( ... ) { Stop(); throw; }
    }

    ~EXECUTOR() { Stop(); }

    void Run( std::size_t count, std::function<void( std::size_t )> job )
    {
        {
            std::lock_guard lock( m_mutex );
            m_job = std::move( job );
            m_count = count;
            m_next = 0;
            m_active = m_threads.size();
            ++m_generation;
        }
        m_wake.notify_all();
        Drain();
        std::unique_lock lock( m_mutex );
        m_done.wait( lock, [&] { return m_active == 0; } );
        m_job = {};
    }

private:
    void Drain()
    {
        for( std::size_t index; ( index = m_next.fetch_add( 1 ) ) < m_count; )
            m_job( index ); // The coordinator captures exceptions per device.
    }

    void Stop()
    {
        {
            std::lock_guard lock( m_mutex );
            m_quit = true;
        }
        m_wake.notify_all();
        for( auto& thread : m_threads ) thread.join();
    }

    std::vector<std::thread> m_threads;
    std::mutex m_mutex;
    std::condition_variable m_wake, m_done;
    bool m_quit = false;
    std::size_t m_generation = 0, m_active = 0, m_count = 0;
    std::atomic<std::size_t> m_next{ 0 };
    std::function<void( std::size_t )> m_job;
};

struct VALUE
{
    JSContext* context;
    JSValue value;
    VALUE( JSContext* c, JSValue v ) : context( c ), value( v ) {}
    ~VALUE() { JS_FreeValue( context, value ); }
    VALUE( const VALUE& ) = delete;
};

std::string String( JSContext* context, JSValueConst value )
{
    const char* text = JS_ToCString( context, value );
    if( !text )
        return "JavaScript conversion failed";
    std::string result = text;
    JS_FreeCString( context, text );
    return result;
}

struct DEVICE
{
    PROGRAMMABLE_DEVICE_CONFIG config;
    JSRuntime* runtime = nullptr;
    JSContext* context = nullptr;
    JSValue object = JS_UNDEFINED;
    JSValue inputCache = JS_UNDEFINED;
    std::vector<PROGRAMMABLE_PIN_INPUT> cachedInputs;
    std::vector<PROGRAMMABLE_PIN_INPUT> inputSnapshot;
    int interrupts = 0;
    double next = 0.0;
    std::set<std::string> pins;
    std::map<std::string, PROGRAMMABLE_PIN_STATE> states;
    bool needsInputs = true;
    bool cooperative = false;
    bool boundedWindows = false;
    bool idleCapable = false;
    bool heldCapable = false;
    bool immutableInputSnapshots = false;
    double idleUntil = 0;
    double frontier = 0, actualTime = 0, cost = 1e-4;
    std::vector<PROGRAMMABLE_PIN_STATE> pending;
    std::size_t consumed = 0;
    std::exception_ptr failure;

    explicit DEVICE( const PROGRAMMABLE_DEVICE_CONFIG& c ) : config( c ) {}
    ~DEVICE()
    {
        if( context )
        {
            JS_UpdateStackTop( runtime );
            JS_FreeValue( context, object );
            JS_FreeValue( context, inputCache );
            JS_FreeContext( context );
        }
        if( runtime )
            JS_FreeRuntime( runtime );
    }

    [[noreturn]] void Error( const std::string& message ) const
    {
        throw std::runtime_error( "Programmable device " + config.id + ": " + message );
    }

    void Check( JSValueConst result )
    {
        if( JS_IsException( result ) )
        {
            VALUE error( context, JS_GetException( context ) );
            std::string message = String( context, error.value );
            VALUE stack( context, JS_GetPropertyStr( context, error.value, "stack" ) );
            if( !JS_IsUndefined( stack.value ) )
                message += "\n" + String( context, stack.value );
            if( interrupts > MAX_INTERRUPTS )
                message = "script execution budget exceeded";
            Error( message );
        }
    }

    JSValue Parse( const JSON& json )
    {
        std::string text = json.dump();
        JSValue result = JS_ParseJSON( context, text.c_str(), text.size(), "device.json" );
        Check( result );
        return result;
    }

    JSValue Call( const char* method, int argc = 0, JSValueConst* argv = nullptr )
    {
        // Configure runs on the control thread; accepted solver callbacks can
        // subsequently advance this context on the ngspice thread, sequentially.
        JS_UpdateStackTop( runtime );
        VALUE fn( context, JS_GetPropertyStr( context, object, method ) );
        if( !JS_IsFunction( context, fn.value ) )
            Error( std::string( "missing synchronous runtime method " ) + method );
        interrupts = 0;
        JSValue result = JS_Call( context, fn.value, object, argc, argv );
        Check( result );
        return result;
    }

    JSValue Inputs( const std::vector<PROGRAMMABLE_PIN_INPUT>& inputs )
    {
        std::size_t count = 0;
        bool same = !JS_IsUndefined( inputCache );
        for( const auto& input : inputs )
        {
            if( input.device != config.id ) continue;
            // The coordinator validates all pins before dispatching any job.
            same = same && count < cachedInputs.size()
                && input.pin == cachedInputs[count].pin && input.voltage == cachedInputs[count].voltage;
            ++count;
        }
        if( same && count == cachedInputs.size() ) return JS_DupValue( context, inputCache );

        // Inputs are immutable electrical snapshots. Reuse equal snapshots and
        // construct changed ones directly, avoiding JSON encode/parse per us.
        VALUE array( context, JS_NewArray( context ) ); Check( array.value );
        std::size_t index=0;
        for( const auto& input : inputs )
        {
            if( input.device != config.id ) continue;
            const bool reuse=index<cachedInputs.size()&&!JS_IsUndefined(inputCache)
                &&input.pin==cachedInputs[index].pin&&input.voltage==cachedInputs[index].voltage;
            VALUE item( context, reuse?JS_GetPropertyUint32(context,inputCache,index):JS_NewObject(context) );Check(item.value);
            if( (!reuse&&(JS_SetPropertyStr( context, item.value, "pin",
                    JS_NewStringLen( context, input.pin.data(), input.pin.size() ) ) < 0
                || JS_SetPropertyStr( context, item.value, "voltage", JS_NewFloat64( context, input.voltage ) ) < 0
                || JS_FreezeObject( context, item.value ) < 0))
                || JS_SetPropertyUint32( context, array.value, static_cast<std::uint32_t>(index),
                    JS_DupValue( context, item.value ) ) < 0 )
                Check( JS_EXCEPTION );
            if(index<cachedInputs.size())cachedInputs[index]=input;else cachedInputs.push_back(input);
            ++index;
        }
        cachedInputs.resize(index);
        if( JS_FreezeObject( context, array.value ) < 0 ) Check( JS_EXCEPTION );
        JS_FreeValue( context, inputCache );
        inputCache = JS_DupValue( context, array.value );
        return JS_DupValue( context, array.value );
    }

    bool SameInputs(const std::vector<PROGRAMMABLE_PIN_INPUT>& inputs) const
    {
        if(JS_IsUndefined(inputCache))return false;
        std::size_t count=0;
        for(const auto& input:inputs)if(input.device==config.id)
        {
            if(count>=cachedInputs.size()||input.pin!=cachedInputs[count].pin||input.voltage!=cachedInputs[count].voltage)return false;
            ++count;
        }
        return count==cachedInputs.size();
    }

    void Initialize()
    {
        if( config.id.empty() || config.id.size() > 256 || config.device.empty()
            || config.device.size() > 256 || config.engine != "javascript" )
            Error( "invalid device identity or unsupported execution engine" );
        if( config.source.empty() || config.source.size() > MAX_SOURCE
            || config.firmware.size() > 16 * 1024 * 1024 || config.eeprom.size() > 1024 * 1024 )
            Error( "empty or oversized program/module" );
        if( !std::isfinite( config.clockHz ) || config.clockHz <= 0 || config.clockHz > 1e10
            || !std::isfinite( config.quantumSeconds ) || config.quantumSeconds < 1e-9
            || config.quantumSeconds > 0.01 || config.optionsJson.size() > 1024 * 1024 )
            Error( "invalid clock, sampling interval or options" );
        if( !std::isfinite( config.autonomousWindowSeconds ) || config.autonomousWindowSeconds < 0
            || config.autonomousWindowSeconds > .001 ) Error( "invalid autonomous execution window" );
        if( config.pins.size() > 1024 )
            Error( "too many device pins" );
        for( const std::string& pin : config.pins )
        {
            if( pin.empty() || pin.size() > 256 || !pins.insert( pin ).second )
                Error( "invalid or duplicate pin ID" );
            states[pin] = { config.id, pin, PROGRAMMABLE_DRIVE::HIGH_IMPEDANCE, 0.0 };
        }
        JSON options;
        try
        {
            options = JSON::parse( config.optionsJson );
        }
        catch( const JSON::exception& )
        {
            Error( "invalid runtime options JSON" );
        }
        if( !options.is_object() )
            Error( "runtime options must be an object" );
        runtime = JS_NewRuntime();
        if( !runtime )
            Error( "cannot allocate JavaScript interpreter" );
        // ESP programming exchanges bounded flash snapshots as hex strings.
        // Reserve room for the old/new images and serialization at 16 MiB.
        const bool esp=config.device=="esp8266"||config.device=="esp32";
        JS_SetMemoryLimit( runtime, esp?64*1024*1024+24*config.firmware.size():64*1024*1024 );
        JS_SetMaxStackSize( runtime, 512 * 1024 );
        JS_SetCanBlock( runtime, false );
        JS_SetInterruptHandler( runtime, []( JSRuntime*, void* opaque ) -> int {
            return ++static_cast<DEVICE*>( opaque )->interrupts > MAX_INTERRUPTS;
        }, this );
        context = JS_NewContext( runtime );
        if( !context )
            Error( "cannot allocate JavaScript context" );
        InstallAvrAccelerator( context, &interrupts );
        InstallCortexAccelerator( context );
        if(config.device=="esp8266"||config.device=="esp32")InstallEspAccelerator( context );
        // No libc, std/os modules, importer or event loop is installed. The
        // bounded native AVR helper only operates on validated memory buffers.
        // Remove wall-clock/random/blocking globals to keep execution deterministic.
        static const char sandbox[] =
            "delete globalThis.Date; delete globalThis.Atomics;"
            "delete globalThis.SharedArrayBuffer; delete globalThis.performance; delete Math.random;";
        VALUE restricted( context, JS_Eval( context, sandbox, sizeof( sandbox ) - 1,
                                           "sandbox.js", JS_EVAL_TYPE_GLOBAL ) );
        Check( restricted.value );
        interrupts = 0;
        VALUE script( context, JS_Eval( context, config.source.c_str(), config.source.size(),
                                       "device-module.js", JS_EVAL_TYPE_GLOBAL ) );
        Check( script.value );
        VALUE global( context, JS_GetGlobalObject( context ) );
        VALUE factory( context, JS_GetPropertyStr( context, global.value, "createDevice" ) );
        if( !JS_IsFunction( context, factory.value ) )
            Error( "module must define globalThis.createDevice(config)" );
        JSON description = { { "id", config.id }, { "device", config.device },
                             { "clockHz", config.clockHz }, { "options", options },
                             { "pins", config.pins }, { "quantumSeconds", config.quantumSeconds } };
        VALUE arg( context, Parse( description ) );
        // Images are bytes, not JSON numbers. A 2 MiB STM32 image represented as
        // boxed array elements exhausts the 64 MiB interpreter budget before
        // the backend can allocate its Flash. Copies stay private to this
        // context; Reset still rebuilds them from the frozen host images.
        for( const auto& [name, bytes] : { std::pair{ "firmware", &config.firmware },
                                         std::pair{ "eeprom", &config.eeprom } } )
        {
            JSValue image = JS_NewUint8ArrayCopy( context, bytes->data(), bytes->size() );
            Check( image );
            if( JS_SetPropertyStr( context, arg.value, name, image ) < 0 ) Check( JS_EXCEPTION );
        }
        interrupts = 0;
        object = JS_Call( context, factory.value, global.value, 1, &arg.value );
        Check( object );
        if( !JS_IsObject( object ) )
            Error( "factory must return a synchronous runtime object" );
        VALUE prepare( context, JS_GetPropertyStr( context, object, "prepareWindow" ) );
        VALUE bounded(context,JS_GetPropertyStr(context,object,"boundedWindows"));
        boundedWindows=JS_IsBool(bounded.value)&&JS_ToBool(context,bounded.value);
        cooperative = (config.autonomousWindowSeconds > 0 || boundedWindows) && JS_IsFunction( context, prepare.value );
        VALUE idle(context,JS_GetPropertyStr(context,object,"prepareIdleWindow"));
        VALUE horizon(context,JS_GetPropertyStr(context,object,"idleUntil"));
        idleCapable=cooperative&&JS_IsFunction(context,idle.value)&&JS_IsFunction(context,horizon.value);
        VALUE held(context,JS_GetPropertyStr(context,object,"prepareHeldWindow"));
        heldCapable=JS_IsFunction(context,held.value);
        VALUE immutable(context,JS_GetPropertyStr(context,object,"immutableInputSnapshots"));
        immutableInputSnapshots=JS_IsBool(immutable.value)&&JS_ToBool(context,immutable.value);
        UpdateNext( 0.0 );
    }

    void UpdateNext( double time )
    {
        VALUE result( context, Call( "nextEventTime" ) );
        if( !JS_IsNumber( result.value ) || JS_ToFloat64( context, &next, result.value ) < 0
            || std::isnan( next ) || next <= time )
            Error( "nextEventTime must be after the confirmed simulated time" );
        // Even a quiet backend must sample electrical inputs on its configured quantum.
        next = std::min( next, time + config.quantumSeconds );
        idleUntil=time;
        if(idleCapable)
        {
            VALUE horizon(context,Call("idleUntil"));double value=0;
            if(!JS_IsNumber(horizon.value)||JS_ToFloat64(context,&value,horizon.value)<0||std::isnan(value)||value<time)
                Error("idleUntil must be at or after the confirmed simulated time");
            idleUntil=std::min(value,time+config.autonomousWindowSeconds);
        }
    }

    std::vector<PROGRAMMABLE_PIN_STATE> Advance(
            double from, double& to, const std::vector<PROGRAMMABLE_PIN_INPUT>& inputs,bool idle=false,bool held=false )
    {
        JS_UpdateStackTop( runtime );
        VALUE prepareMethod( context, JS_GetPropertyStr( context, object, "prepareWindow" ) );
        const bool adaptive = held || ( (config.autonomousWindowSeconds > 0 || boundedWindows) && JS_IsFunction( context, prepareMethod.value ) );
        this->cooperative = adaptive;
        if( !adaptive ) needsInputs = true;
        if( adaptive ) to = std::min( to, from + ( config.autonomousWindowSeconds > 0 ? config.autonomousWindowSeconds
                                                  : held ? .001 : config.quantumSeconds ) );
        if( config.autonomousWindowSeconds > 0 && !adaptive ) to = std::min( to, from + config.quantumSeconds );
        VALUE time( context, JS_NewFloat64( context, to ) );
        VALUE arg( context, Inputs( inputs ) );
        JSValueConst args[] = { time.value, arg.value, JS_TRUE };
        VALUE result( context, Call( held ? "prepareHeldWindow" : idle ? "prepareIdleWindow" : adaptive ? "prepareWindow" : "advanceTo", immutableInputSnapshots?3:2, args ) );
        if( adaptive )
        {
            VALUE barrier( context, JS_GetPropertyStr( context, result.value, "needsInputs" ) );
            needsInputs = !JS_IsBool( barrier.value ) || JS_ToBool( context, barrier.value );
            VALUE reached( context, JS_GetPropertyStr( context, result.value, "time" ) );
            double at = 0;
            if( !JS_IsNumber( reached.value ) || JS_ToFloat64( context, &at, reached.value ) < 0
                || !std::isfinite( at ) || at <= from || at > to )
                Error( "invalid cooperative input boundary [from, reached, requested]: "
                       + JSON::array( { from, at, to } ).dump() );
            to = at;
        }
        VALUE transitions( context, adaptive ? JS_GetPropertyStr( context, result.value, "events" )
                                            : JS_DupValue( context, result.value ) );
        if( !JS_IsArray( transitions.value ) )
            Error( "advanceTo must return an array of pin transitions" );
        VALUE lengthValue( context, JS_GetPropertyStr( context, transitions.value, "length" ) );
        std::uint32_t count = 0;
        if( JS_ToUint32( context, &count, lengthValue.value ) < 0 || count > MAX_EVENTS )
            Error( "too many pin transitions in one step" );
        std::vector<PROGRAMMABLE_PIN_STATE> events;
        double previous = from;
        for( std::uint32_t i = 0; i < count; ++i )
        {
            VALUE event( context, JS_GetPropertyUint32( context, transitions.value, i ) );
            VALUE pin( context, JS_GetPropertyStr( context, event.value, "pin" ) );
            VALUE drive( context, JS_GetPropertyStr( context, event.value, "drive" ) );
            VALUE stamp( context, JS_GetPropertyStr( context, event.value, "time" ) );
            std::int32_t mode = -1;
            double at = 0.0;
            std::string name = String( context, pin.value );
            if( !pins.count( name ) || !JS_IsNumber( drive.value )
                || JS_ToInt32( context, &mode, drive.value ) < 0 || mode < 0 || mode > 5
                || !JS_IsNumber( stamp.value ) || JS_ToFloat64( context, &at, stamp.value ) < 0
                || !std::isfinite( at ) || at < previous - 1e-15 || at > to + 1e-15 )
                Error( "invalid, unordered or out-of-window pin transition: "
                    + JSON{{"pin",name},{"drive",mode},{"time",at},{"previous",previous},{"from",from},{"to",to}}.dump() );
            at = std::clamp( at, from, to );
            previous = at;
            PROGRAMMABLE_PIN_STATE state{ config.id, name, static_cast<PROGRAMMABLE_DRIVE>( mode ), at };
            if( state.drive == PROGRAMMABLE_DRIVE::ANALOG )
            {
                VALUE level( context, JS_GetPropertyStr( context, event.value, "level" ) );
                if( !JS_IsNumber( level.value ) || JS_ToFloat64( context, &state.level, level.value ) < 0
                    || !std::isfinite( state.level ) || state.level < 0 || state.level > 1 )
                    Error( "analog pin level must be between zero and one" );
            }
            events.push_back( std::move( state ) );
        }
        UpdateNext( to );actualTime=to;
        return events;
    }

    void FlushDeferred()
    {
        if(actualTime>=frontier)return;
        double to=frontier;
        const auto events=Advance(actualTime,to,cachedInputs,true);
        if(to!=frontier||!events.empty())Error("Deferred idle interval produced an unannounced event");
    }
};
} // namespace

struct PROGRAMMABLE_RUNTIME::IMPL
{
    std::vector<std::unique_ptr<DEVICE>> devices;
    std::unordered_map<std::string, DEVICE*> byId;
    std::vector<DEVICE*> ready;
    double time = 0.0;
    bool cooperative = false, failed = false;
    unsigned maxWorkers = 0;
    STATISTICS statistics;
    std::unique_ptr<EXECUTOR> executor;
    ESP_VIRTUAL_NETWORK espNetwork;
};

PROGRAMMABLE_RUNTIME::PROGRAMMABLE_RUNTIME() : m_impl( std::make_unique<IMPL>() ) {}
PROGRAMMABLE_RUNTIME::~PROGRAMMABLE_RUNTIME() = default;

void PROGRAMMABLE_RUNTIME::Configure( const std::vector<PROGRAMMABLE_DEVICE_CONFIG>& configs,
                                      unsigned maxWorkers )
{
    if( configs.size() > 32 )
        throw std::runtime_error( "Too many programmable devices (maximum 32)" );
    auto impl = std::make_unique<IMPL>();
    impl->maxWorkers = maxWorkers;
    std::set<std::string> names;
    for( const auto& config : configs )
    {
        if( !names.insert( config.id ).second )
            throw std::runtime_error( "Duplicate programmable device ID: " + config.id );
        auto device = std::make_unique<DEVICE>( config );
        device->Initialize();
        impl->cooperative |= device->cooperative;
        impl->byId.emplace( config.id, device.get() );
        impl->devices.push_back( std::move( device ) );
    }
    impl->ready.reserve( configs.size() );
    impl->espNetwork.Configure(configs);
    const unsigned available = std::thread::hardware_concurrency();
    // Leave capacity for the editor/analog solver; never pin a context to a CPU.
    const unsigned limit = maxWorkers ? maxWorkers : available > 2 ? available - 2 : 1;
    impl->statistics.workerThreads = configs.empty() ? 0
            : std::min<unsigned>( configs.size(), limit ) - 1;
    if( impl->statistics.workerThreads )
        impl->executor = std::make_unique<EXECUTOR>( impl->statistics.workerThreads );
    m_impl = std::move( impl );
}

void PROGRAMMABLE_RUNTIME::Reset()
{
    std::vector<PROGRAMMABLE_DEVICE_CONFIG> configs;
    for( const auto& device : m_impl->devices )
        configs.push_back( device->config );
    Configure( configs, m_impl->maxWorkers );
}

std::vector<PROGRAMMABLE_PIN_STATE> PROGRAMMABLE_RUNTIME::AdvanceTo(
        double time, const std::vector<PROGRAMMABLE_PIN_INPUT>& inputs,bool inputsHeldWhileIdle,bool allowDeferredIdle )
{
    if( !std::isfinite( time ) || time < m_impl->time )
        throw std::runtime_error( "Programmable runtime time must be finite and monotonic" );
    if( m_impl->failed ) throw std::runtime_error( "Reset the failed programmable runtime before continuing" );
    // A radio frame can interrupt another CPU without changing a copper pin.
    // Bound every private window at the next virtual network delivery point,
    // so all peers can drain/inject frames on the same confirmed frontier.
    time=std::min(time,m_impl->espNetwork.Deadline());
    auto& ready = m_impl->ready;
    ready.clear();
    unsigned expensive = 0;
    for( const auto& device : m_impl->devices )
    {
        device->inputSnapshot.clear();
        if( device->frontier == m_impl->time )
        {
            ready.push_back( device.get() );
            if( device->cost >= 20e-6 && time - device->frontier > device->config.quantumSeconds * 8 )
                ++expensive;
        }
    }
    for( const auto& input : inputs )
    {
        const auto found = m_impl->byId.find( input.device );
        if( found == m_impl->byId.end() )
            throw std::runtime_error( "Unknown programmable input device: " + input.device );
        auto& device = *found->second;
        if( !device.pins.count( input.pin ) || !std::isfinite( input.voltage ) )
            device.Error( "unknown pin or non-finite electrical input" );
        if( m_impl->devices.size() > 1 )
            device.inputSnapshot.push_back( input );
    }
    // Authorize the complete cohort before dispatching any device. One changed
    // input invalidates the grant for every peer, including already idle CPUs.
    bool idle=inputsHeldWhileIdle&&SafeIdleUntil()>=time;
    if(idle)for(const auto& device:m_impl->devices)
        if(device->frontier>time||!device->SameInputs(m_impl->devices.size()==1?inputs:device->inputSnapshot)){idle=false;break;}
    if(idle)
    {
        // Independent quantum grids need not coincide. Overlapping quiet
        // intervals can be aligned without running a peer past a wake-up or
        // an unpublished electrical edge. Advance every lagging quiet context.
        ready.clear();
        for(const auto& device:m_impl->devices)if(device->frontier<time)ready.push_back(device.get());
    }
    std::vector<DEVICE*> quiet;
    if(allowDeferredIdle)
    {
        std::erase_if(ready,[&](DEVICE* device){
            if(device->frontier!=m_impl->time||!device->idleCapable||device->idleUntil<=device->frontier
                ||device->consumed<device->pending.size()
                ||!device->SameInputs(m_impl->devices.size()==1?inputs:device->inputSnapshot))return false;
            quiet.push_back(device);time=std::min(time,device->idleUntil);return true;
        });
    }
    expensive=std::count_if(ready.begin(),ready.end(),[&](const auto* device){return device->cost>=20e-6&&time-device->frontier>device->config.quantumSeconds*8;});
    // With every other CPU quiet, this context has the complete, stable input
    // snapshot until the earliest quiet horizon. Its own output edges still
    // yield for analog feedback. No grant applies to a peer ahead of Time().
    DEVICE* heldPeer=allowDeferredIdle&&ready.size()==1&&quiet.size()+1==m_impl->devices.size()
        &&ready.front()->heldCapable?ready.front():nullptr;
    auto advance = [&]( std::size_t index, bool quietWake = false )
    {
        auto& device = *ready[index];
        double to = time;
        // Fixed-rate backends still sample on their own quantum when another
        // context has cooperative lookahead. Legacy fixed-only calls retain
        // their explicit caller-supplied interval.
        if( m_impl->cooperative && m_impl->devices.size() > 1 && !device.cooperative )
            to = std::min( to, device.frontier + device.config.quantumSeconds );
        const auto start = std::chrono::steady_clock::now();
        try
        {
            const auto& snapshot=m_impl->devices.size()==1?inputs:device.inputSnapshot;
            if(device.actualTime<device.frontier&&!device.SameInputs(snapshot))device.FlushDeferred();
            const bool deferred=device.actualTime<device.frontier;
            if(deferred)to=std::min(to,device.idleUntil);
            device.pending = device.Advance(device.actualTime,to,snapshot,idle||deferred||quietWake,&device==heldPeer);
            if(to<device.frontier||std::any_of(device.pending.begin(),device.pending.end(),[&](const auto& event){return event.time<device.frontier-1e-15;}))
                device.Error("Deferred idle execution crossed the confirmed frontier");
            device.consumed = 0;
            device.frontier = to;
        }
        catch( ... ) { device.failure = std::current_exception(); }
        device.cost = std::chrono::duration<double>( std::chrono::steady_clock::now() - start ).count();
    };
    if( m_impl->executor && expensive >= 2 )
    {
        m_impl->executor->Run( ready.size(), [&]( std::size_t index ) { advance( index ); } );
        ++m_impl->statistics.parallelBatches;
    }
    else
        for( std::size_t i = 0; i < ready.size(); ++i ) advance( i );
    // Active CPUs choose the next causal boundary first. Quiet peers only
    // defer to that common time, never ahead of a peer's published edge.
    double accepted=time;
    for(const auto& device:m_impl->devices)
        if(std::find(quiet.begin(),quiet.end(),device.get())==quiet.end())accepted=std::min(accepted,device->frontier);
    for(auto* device:quiet)if(accepted>=device->idleUntil)
    {
        ready.push_back(device);advance(ready.size()-1,true);
        if(!device->failure&&device->frontier!=accepted)
            device->failure=std::make_exception_ptr(std::runtime_error("Idle backend "+device->config.id
                +" yielded before its declared quiet horizon [reached, expected]: "
                +JSON::array({device->frontier,accepted}).dump()));
    }
    for(auto* device:quiet)if(accepted<device->idleUntil)
    {
        device->frontier=accepted;device->next=std::min(device->idleUntil,accepted+device->config.quantumSeconds);
        device->needsInputs=true;
    }
    m_impl->statistics.windows += ready.size();
    // Drain every task before propagating the first error in configuration order.
    for( const auto* device : ready )
        if( device->failure )
        {
            m_impl->failed = true;
            std::rethrow_exception( device->failure );
        }

    // A fast context can be ahead of a peer's input barrier. Keep its private
    // window and publish only through the common, causally confirmed frontier.
    // At most one bounded window is retained for each device.
    for( const auto& device : m_impl->devices ) time = std::min( time, device->frontier );
    // Coincident independently accumulated deadlines can differ by a few ULPs.
    // Coalesce arithmetic roundoff, without using the much larger electrical
    // sampling tolerance or moving real firmware edges to another sample.
    const double roundoff = std::max( 1e-15, 8 * std::numeric_limits<double>::epsilon() * std::abs( time ) );
    for( const auto& device : m_impl->devices )
    {
        if( device->frontier - time <= roundoff )
        {
            // Keep the synchronized interpreter timestamp on the same ULP
            // boundary. A genuinely deferred context retains its older time.
            if( device->actualTime == device->frontier ) device->actualTime = time;
            device->frontier = time;
        }
    }
    std::vector<PROGRAMMABLE_PIN_STATE> events;
    for( const auto& device : m_impl->devices )
    {
        while( device->consumed < device->pending.size()
               && device->pending[device->consumed].time <= time + roundoff )
        {
            auto event = device->pending[device->consumed++];
            event.time = std::min( event.time, time );
            if( std::abs( event.time - m_impl->time ) <= roundoff ) event.time = m_impl->time;
            device->states[event.pin] = event;
            events.push_back( event );
        }
    }
    std::stable_sort( events.begin(), events.end(), []( const auto& a, const auto& b ) {
        return a.time < b.time;
    } );
    m_impl->time = time;
    try
    {
        m_impl->espNetwork.Pump(time,[this](const auto& id){return ProgrammingReady(id);},
            [this](const auto& id,const auto& frames,const auto& link){return ExchangeNetwork(id,frames,link);});
    }
    catch(...){m_impl->failed=true;throw;}
    return events;
}

bool PROGRAMMABLE_RUNTIME::ProgrammingReady(const std::string& id) const
{
    const auto found=m_impl->byId.find(id);
    return !m_impl->failed&&found!=m_impl->byId.end()&&found->second->frontier==m_impl->time;
}

std::string PROGRAMMABLE_RUNTIME::DebugCommand(const std::string& id,const std::string& request)
{
    const auto found=m_impl->byId.find(id);
    if(found==m_impl->byId.end()||!ProgrammingReady(id)||request.size()>65536)
        throw std::runtime_error("Debug request requires a confirmed target frontier");
    auto& d=*found->second;
    const auto options=JSON::parse(d.config.optionsJson);
    if(!d.config.device.starts_with("stm32")||options.value("gdbEnabled",0.)!=1)
        throw std::runtime_error("STM32 GDB debugging is disabled");
    d.FlushDeferred();d.idleUntil=d.frontier;
    VALUE arg(d.context,d.Parse(JSON::parse(request)));
    VALUE value(d.context,d.Call("debugCommand",1,&arg.value));
    VALUE encoded(d.context,JS_JSONStringify(d.context,value.value,JS_UNDEFINED,JS_UNDEFINED));d.Check(encoded.value);
    auto result=String(d.context,encoded.value);
    if(result.size()>65536)d.Error("Debug response exceeds its bound");
    return result;
}

std::vector<std::uint8_t> PROGRAMMABLE_RUNTIME::ProgramFirmware(const std::string& id,
        const std::string& operation,const std::vector<std::uint8_t>& image)
{
    const auto found=m_impl->byId.find(id);
    if(found==m_impl->byId.end())throw std::runtime_error("Unknown programming target");
    auto& d=*found->second;
    const auto options=JSON::parse(d.config.optionsJson);
    const bool esp=d.config.device=="esp8266"||d.config.device=="esp32";
    if(esp)
    {
        const auto capacity=d.config.firmware.size();
        if(d.frontier!=m_impl->time||options.value("espIde",0.)!=1
            ||(operation!="begin"&&operation!="commit"&&operation!="abort"&&operation!="reset")
            ||(operation=="commit"?image.size()!=capacity:!image.empty()))
            d.Error("Invalid ESP programming operation or unconfirmed frontier");
        d.FlushDeferred();d.idleUntil=d.frontier;
        std::string hex;hex.reserve(image.size()*2);const char* digits="0123456789abcdef";
        for(auto b:image){hex+=digits[b>>4];hex+=digits[b&15];}
        VALUE arg(d.context,d.Parse(JSON{{"operation",operation},{"imageHex",std::move(hex)},{"time",m_impl->time}}));
        VALUE value(d.context,d.Call("programFirmware",1,&arg.value));
        if(!JS_IsString(value.value))d.Error("Invalid ESP programmer response");
        const auto output=String(d.context,value.value);
        if(output.size()!=(operation=="begin"?capacity*2:0))d.Error("Invalid ESP flash size");
        std::vector<std::uint8_t> bytes;bytes.reserve(output.size()/2);
        auto digit=[&](char c)->unsigned{if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;d.Error("Invalid ESP flash encoding");return 0;};
        for(std::size_t i=0;i<output.size();i+=2)bytes.push_back((digit(output[i])<<4)|digit(output[i+1]));
        return bytes;
    }
    const auto* board=ArduinoBoard(options.value("arduinoBoard",""));
    if(!board||d.frontier!=m_impl->time||d.config.device!=board->device
        ||options.value("arduinoIde",0.)!=1
        ||(operation!="begin"&&operation!="commit"&&operation!="abort")
        ||(operation=="commit"?image.size()!=board->flash:!image.empty()))
        d.Error("Invalid board programming operation or unconfirmed frontier");
    d.FlushDeferred();d.idleUntil=d.frontier;
    VALUE arg(d.context,d.Parse(JSON{{"operation",operation},{"image",image},{"time",m_impl->time}}));
    VALUE value(d.context,d.Call("programFirmware",1,&arg.value));
    VALUE encoded(d.context,JS_JSONStringify(d.context,value.value,JS_UNDEFINED,JS_UNDEFINED));d.Check(encoded.value);
    const auto text=String(d.context,encoded.value);
    if(text.size()>150000)d.Error("Programmer response exceeds flash bounds");
    const auto output=JSON::parse(text);
    if(!output.is_array()||output.size()!=(operation=="begin"?board->flash:0u))d.Error("Invalid programmer response");
    std::vector<std::uint8_t> bytes;
    for(const auto& byte:output){if(!byte.is_number_unsigned()||byte.get<unsigned>()>255)d.Error("Invalid flash byte");bytes.push_back(byte.get<unsigned>());}
    return bytes;
}

std::vector<HOST_USB_TRANSFER> PROGRAMMABLE_RUNTIME::ExchangeUSB(
        const std::string& id, const std::vector<HOST_USB_TRANSFER>& requests )
{
    const auto found=std::find_if(m_impl->devices.begin(),m_impl->devices.end(),
                                [&](const auto& d){return d->config.id==id;});
    if(found==m_impl->devices.end())throw std::runtime_error("Unknown USB firmware device");
    auto& d=**found;
    if(d.frontier!=m_impl->time||requests.size()>128)d.Error("USB exchange requires a confirmed runtime frontier");
    d.FlushDeferred();d.idleUntil=d.frontier;
    JSON input=JSON::array();
    for(const auto& r:requests)
    {
        if(r.data.size()>16384||r.requestedLength>16384||r.id>9007199254740991ULL)
            d.Error("USB transaction exceeds runtime bounds");
        input.push_back({{"id",r.id},{"type",static_cast<unsigned>(r.type)},
            {"endpoint",r.endpoint},{"address",r.address},{"input",r.input},
            {"setup",r.setup},{"data",r.data},{"requestedLength",r.requestedLength},{"packetSize",r.packetSize}});
    }
    JS_UpdateStackTop(d.runtime);
    VALUE arg(d.context,d.Parse(input));VALUE value(d.context,d.Call("usbExchange",1,&arg.value));
    VALUE encoded(d.context,JS_JSONStringify(d.context,value.value,JS_UNDEFINED,JS_UNDEFINED));d.Check(encoded.value);
    const auto text=String(d.context,encoded.value);
    if(text.size()>1048576)d.Error("USB response batch exceeds runtime bounds");
    const auto output=JSON::parse(text);
    if(!output.is_array()||output.size()>128)d.Error("Invalid USB response batch");
    std::vector<HOST_USB_TRANSFER> result;
    for(const auto& item:output)
    {
        const double completedAt=item.at("at").get<double>();
        if(!std::isfinite(completedAt)||completedAt<0||completedAt>m_impl->time+1e-12)
            d.Error("USB completion is outside the accepted simulation frontier");
        HOST_USB_TRANSFER r;r.id=item.at("id").get<std::uint64_t>();
        const auto type=item.at("type").get<unsigned>(),status=item.at("result").get<unsigned>();
        if(type>8||status<1||status>5)d.Error("Invalid USB response type");
        r.type=static_cast<HOST_USB_TRANSFER::TYPE>(type);r.result=static_cast<HOST_USB_TRANSFER::RESULT>(status);
        r.endpoint=item.at("endpoint").get<unsigned>();r.input=item.at("input").get<bool>();
        r.data=item.at("data").get<std::vector<std::uint8_t>>();r.requestedLength=item.at("requestedLength").get<std::size_t>();
        if(r.endpoint>7||r.data.size()>16384||r.requestedLength>16384||r.id>9007199254740991ULL)
            d.Error("Invalid USB response size");
        result.push_back(std::move(r));
    }
    return result;
}

std::vector<HOST_NETWORK_FRAME> PROGRAMMABLE_RUNTIME::ExchangeNetwork(
        const std::string& id, const std::vector<HOST_NETWORK_FRAME>& frames, const HOST_NETWORK_LINK& link )
{
    const auto found=std::find_if(m_impl->devices.begin(),m_impl->devices.end(),[&](const auto& d){return d->config.id==id;});
    if(found==m_impl->devices.end())throw std::runtime_error("Unknown network firmware device");
    auto& d=**found;
    if(d.frontier!=m_impl->time||frames.size()>32||link.phyAddress>31)
        d.Error("Network exchange requires a confirmed runtime frontier and bounded link parameters");
    d.FlushDeferred();d.idleUntil=d.frontier;
    JSON input=JSON::array();
    for(const auto& f:frames){
        if(f.layer!=HOST_NETWORK_FRAME::LAYER::ETHERNET||f.bytes.size()<14||f.bytes.size()>1518)
            d.Error("Invalid Ethernet input frame");
        input.push_back(f.bytes);
    }
    JS_UpdateStackTop(d.runtime);
    VALUE args[]={VALUE(d.context,d.Parse(input)),VALUE(d.context,d.Parse(JSON{{"connected",link.connected},{"phyAddress",link.phyAddress},{"pins",link.pins}}))};
    JSValue raw[]={args[0].value,args[1].value};
    VALUE value(d.context,d.Call("networkExchange",2,raw));
    VALUE encoded(d.context,JS_JSONStringify(d.context,value.value,JS_UNDEFINED,JS_UNDEFINED));d.Check(encoded.value);
    const auto text=String(d.context,encoded.value);
    if(text.size()>262144)d.Error("Ethernet response batch exceeds runtime bounds");
    const auto output=JSON::parse(text);
    if(!output.is_array()||output.size()>32)d.Error("Invalid Ethernet response batch");
    std::vector<HOST_NETWORK_FRAME> result;
    for(const auto& item:output){
        HOST_NETWORK_FRAME f;f.source=id;f.acceptedTime=item.at("at").get<double>();
        if(!std::isfinite(f.acceptedTime)||f.acceptedTime<0||f.acceptedTime>m_impl->time+1e-12)
            d.Error("Ethernet output is outside the accepted simulation frontier");
        const auto& bytes=item.at("bytes");
        if(!bytes.is_array()||bytes.size()<14||bytes.size()>1518)d.Error("Invalid Ethernet output size");
        for(const auto& b:bytes){if(!b.is_number_unsigned()||b.get<unsigned>()>255)d.Error("Invalid Ethernet output byte");f.bytes.push_back(b.get<unsigned>());}
        result.push_back(std::move(f));
    }
    return result;
}

std::vector<PROGRAMMABLE_PIN_STATE> PROGRAMMABLE_RUNTIME::States() const
{
    std::vector<PROGRAMMABLE_PIN_STATE> result;
    for( const auto& device : m_impl->devices )
        for( const auto& entry : device->states )
            result.push_back( entry.second );
    return result;
}

std::map<std::string, std::string> PROGRAMMABLE_RUNTIME::Presentation() const
{
    std::map<std::string, std::string> result;
    for( const auto& device : m_impl->devices )
    {
        auto& d = *device;
        if(d.frontier>m_impl->time+1e-15)continue;
        d.FlushDeferred();
        JS_UpdateStackTop(d.runtime);
        VALUE fn(d.context,JS_GetPropertyStr(d.context,d.object,"presentation"));
        if(!JS_IsFunction(d.context,fn.value))continue;
        VALUE value(d.context,d.Call("presentation"));
        VALUE encoded(d.context,JS_JSONStringify(d.context,value.value,JS_UNDEFINED,JS_UNDEFINED));
        d.Check(encoded.value);
        auto json=String(d.context,encoded.value);
        if(json.size()>16384)d.Error("presentation state exceeds 16384 bytes");
        result.emplace(d.config.id,std::move(json));
    }
    return result;
}

double PROGRAMMABLE_RUNTIME::NextEventTime() const
{
    double next = std::numeric_limits<double>::infinity();
    for( const auto& device : m_impl->devices )
    {
        next = std::min( next, device->frontier > m_impl->time ? device->frontier : device->next );
        if( device->consumed < device->pending.size() )
            next = std::min( next, device->pending[device->consumed].time );
    }
    return next;
}

double PROGRAMMABLE_RUNTIME::Time() const { return m_impl->time; }
double PROGRAMMABLE_RUNTIME::HeldInputWindow() const
{
    if(m_impl->devices.size()!=1||!m_impl->devices.front()->heldCapable)return 0;
    const auto window=m_impl->devices.front()->config.autonomousWindowSeconds;
    return window>0?window:.001;
}

double PROGRAMMABLE_RUNTIME::SafeIdleUntil() const
{
    if(m_impl->devices.empty())return m_impl->time;
    double time=std::numeric_limits<double>::infinity(),frontier=m_impl->time;
    for(const auto& device:m_impl->devices)
    {
        if(!device->idleCapable||device->consumed<device->pending.size())return m_impl->time;
        frontier=std::max(frontier,device->frontier);
        time=std::min(time,device->idleUntil);
    }
    return time>=frontier?time:m_impl->time;
}
bool PROGRAMMABLE_RUNTIME::NeedsInputs() const
{
    return m_impl->devices.empty() || std::any_of( m_impl->devices.begin(), m_impl->devices.end(),
            [&]( const auto& device )
            {
                return device->frontier == m_impl->time && ( !device->cooperative || device->needsInputs );
            } );
}

PROGRAMMABLE_RUNTIME::STATISTICS PROGRAMMABLE_RUNTIME::Statistics() const { return m_impl->statistics; }

} // namespace CIRCUITALIVE
