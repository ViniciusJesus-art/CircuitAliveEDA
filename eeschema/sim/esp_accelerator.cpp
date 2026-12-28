/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "esp_accelerator.h"
#include "esp_process.h"
#include <quickjs.h>
#include <nlohmann/json.hpp>
#include <memory>
#include <stdexcept>
namespace CIRCUITALIVE
{
namespace
{
    std::string Text( JSContext* c, JSValueConst value )
    {
        const char* s = JS_ToCString( c, value );
        if( !s )
            throw std::runtime_error( "Invalid ESP argument" );
        std::string result( s );
        JS_FreeCString( c, s );
        return result;
    }
    void Finalize( JSRuntime*, JSValue value )
    {
        delete static_cast<ESP_PROCESS*>( JS_GetOpaque( value, JS_GetClassID( value ) ) );
    }
    JSValue Exchange( JSContext* c, JSValueConst self, int argc, JSValueConst* argv, int classId )
    {
        auto* process = static_cast<ESP_PROCESS*>( JS_GetOpaque2( c, self, classId ) );
        if( !process )
            return JS_EXCEPTION;
        try
        {
            if( argc != 1 )
                throw std::runtime_error( "ESP exchange expects one request" );
            const auto reply = process->Exchange( Text( c, argv[0] ) );
            return JS_ParseJSON( c, reply.data(), reply.size(), "esp-worker.json" );
        }
        catch( const std::exception& e )
        {
            return JS_ThrowInternalError( c, "%s", e.what() );
        }
    }
    JSValue Create( JSContext* c, JSValueConst, int argc, JSValueConst* argv, int classId, JSValue* privateData )
    {
        try
        {
            JSValue    used = JS_GetPropertyStr( c, privateData[0], "used" );
            const bool already = JS_ToBool( c, used );
            JS_FreeValue( c, used );
            if( already )
                throw std::runtime_error( "An ESP runtime context may create only one native MCU" );
            JS_SetPropertyStr( c, privateData[0], "used", JS_TRUE );
            if( argc != 2 )
                throw std::runtime_error( "ESP needs configuration and flash" );
            auto        config = nlohmann::json::parse( Text( c, argv[0] ) );
            std::size_t offset = 0, length = 0, element = 0, total = 0;
            JSValue     buffer = JS_GetTypedArrayBuffer( c, argv[1], &offset, &length, &element );
            if( JS_IsException( buffer ) )
                return buffer;
            auto* bytes = JS_GetArrayBuffer( c, &total, buffer );
            if( !bytes || element != 1 || length > 16 * 1024 * 1024 || offset > total || length > total - offset )
            {
                JS_FreeValue( c, buffer );
                throw std::runtime_error( "Invalid ESP flash buffer" );
            }
            static constexpr char hex[] = "0123456789abcdef";
            std::string           data( length * 2, '0' );
            for( std::size_t i = 0; i < length; ++i )
            {
                data[i * 2] = hex[bytes[offset + i] >> 4];
                data[i * 2 + 1] = hex[bytes[offset + i] & 15];
            }
            JS_FreeValue( c, buffer );
            config["firmware"] = std::move( data );
            config["op"] = "configure";
            auto       process = std::make_unique<ESP_PROCESS>();
            const auto reply = nlohmann::json::parse( process->Exchange( config.dump() ) );
            if( reply.contains( "error" ) )
                throw std::runtime_error( reply.at( "error" ).get<std::string>() );
            JSValue object = JS_NewObjectClass( c, classId );
            if( JS_IsException( object ) )
                return object;
            JS_SetOpaque( object, process.release() );
            return object;
        }
        catch( const std::exception& e )
        {
            return JS_ThrowInternalError( c, "%s", e.what() );
        }
    }
} // namespace
void InstallEspAccelerator( JSContext* c )
{
    JSClassID id = 0;
    JS_NewClassID( JS_GetRuntime( c ), &id );
    JSClassDef definition{};
    definition.class_name = "CircuitAliveEsp";
    definition.finalizer = Finalize;
    JS_NewClass( JS_GetRuntime( c ), id, &definition );
    JSValue prototype = JS_NewObject( c );
    JS_SetPropertyStr( c, prototype, "exchange",
                       JS_NewCFunctionMagic( c, Exchange, "exchange", 1, JS_CFUNC_generic_magic, int( id ) ) );
    JS_SetClassProto( c, id, prototype );
    JSValue privateData = JS_NewObject( c );
    JS_SetPropertyStr( c, privateData, "used", JS_FALSE );
    JSValue global = JS_GetGlobalObject( c );
    JS_SetPropertyStr( c, global, "__caEspCreate", JS_NewCFunctionData( c, Create, 2, int( id ), 1, &privateData ) );
    JS_FreeValue( c, global );
    JS_FreeValue( c, privateData );
}
} // namespace CIRCUITALIVE
