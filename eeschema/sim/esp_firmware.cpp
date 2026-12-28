/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "esp_firmware.h"
#include "memory_image.h"
#include "esp_8266_profile.h"
#include "../../thirdparty/picosha2/picosha2.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <fstream>
#include <stdexcept>
namespace CIRCUITALIVE
{
std::vector<std::uint8_t> LoadEspFirmware( const std::filesystem::path& path, const std::string& format,
                                           std::uint64_t address, const std::string& chip, std::size_t capacity,
                                           std::string& optionsJson )
{
    using JSON = nlohmann::json;
    if( chip != "esp8266" && chip != "esp32" )
        throw std::runtime_error( "Unsupported ESP firmware target" );
    if( capacity < ( chip == "esp32" ? 2 * 1024 * 1024 : 256 * 1024 ) || capacity > MAX_MEMORY_BYTES
        || ( capacity & ( capacity - 1 ) ) )
        throw std::runtime_error( "Invalid ESP flash capacity" );
    auto options = JSON::parse( optionsJson );
    for( const auto* key : { "networkSdk", "networkSymbols", "networkImageBytes" } )
        options.erase( key );
    const bool bundle = format == "caesp" || ( format == "auto" && path.extension() == ".caesp" );
    if( !bundle )
    {
        if( format == "elf" || path.extension() == ".elf" )
            throw std::runtime_error( "ESP boot needs a merged flash BIN or CAESP bundle; convert BIN/ELF with "
                                      "tools/circuitalive/prepare_esp_firmware.py" );
        auto image = EmptyMemory( capacity, 255 );
        LoadMemoryImage( image, path, format, address, 0 );
        if(chip=="esp8266")
        {
            const auto symbols=Esp8266NetworkSymbols(image.data);
            if(!symbols.empty())
            {options["networkSymbols"]=symbols;options["networkSdk"]="arduino-esp8266-3.1.2";options["networkImageBytes"]=image.data.size();}
        }
        optionsJson = options.dump();
        return image.data;
    }
    std::error_code error;
    const auto      size = std::filesystem::file_size( path, error );
    if( error || size > 34 * 1024 * 1024 )
        throw std::runtime_error( "Missing or oversized CAESP firmware bundle" );
    std::ifstream input( path, std::ios::binary );
    const auto    document = JSON::parse( input );
    if( document.at( "schema_version" ) != 1 || document.at( "chip" ) != chip
        || document.at( "flash_bytes" ) != capacity || address )
        throw std::runtime_error( "CAESP chip/flash capacity does not match the selected module" );
    auto data = MemoryUnhex( document.at( "flash" ) );
    if( data.size() > capacity )
        throw std::runtime_error( "CAESP flash data exceeds the selected module" );
    if( picosha2::hash256_hex_string( data ) != document.at( "sha256" ).get<std::string>() )
        throw std::runtime_error( "CAESP flash checksum does not match its symbol profile" );
    const auto payloadSize = data.size();
    data.resize( capacity, 255 );
    if( document.contains( "network_symbols" ) )
    {
        if( chip != "esp8266" || document.value( "sdk", "" ) != "arduino-esp8266-3.1.2"
            || !document.at( "network_symbols" ).is_object() || document.at( "network_symbols" ).size() > 32 )
            throw std::runtime_error( "Unsupported CAESP Wi-Fi SDK profile" );
        options["networkSdk"] = document.at( "sdk" );
        options["networkSymbols"] = document.at( "network_symbols" );
        options["networkImageBytes"] = payloadSize;
    }
    optionsJson = options.dump();
    return data;
}
} // namespace CIRCUITALIVE
