/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <Arduino.h>
#ifdef CA_ESP_BLINK
// WEMOS D1 mini: D4 / GPIO2, active LOW, 250 ms on and 250 ms off.
void setup()
{
    pinMode( LED_BUILTIN, OUTPUT );
    digitalWrite( LED_BUILTIN, HIGH );
}
void loop()
{
    digitalWrite( LED_BUILTIN, LOW );
    delay( 250 );
    digitalWrite( LED_BUILTIN, HIGH );
    delay( 250 );
}
#else
#ifdef CA_ESP8266
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#endif
#include <WiFiUdp.h>
#include <Wire.h>
#include <SPI.h>

WiFiServer server( 80 );
WiFiUDP    datagrams;
#ifndef CA_ESP_PEER_INTERVAL_MS
// A visible connectivity example needs a heartbeat, not a packet flood.
// Set to 10 in build_flags to repeat the original 100 packets/s stress load.
#define CA_ESP_PEER_INTERVAL_MS 100
#endif

void setup()
{
    Serial.begin( 115200 );
    pinMode( 2, OUTPUT );
    pinMode( 4, OUTPUT );
#ifdef CA_ESP_IO
#ifdef CA_ESP8266
    Wire.begin( 4, 5 );
    SPI.begin();
    pinMode( 15, OUTPUT );
    digitalWrite( 15, LOW );
#else
    Wire.begin( 21, 22 );
    SPI.begin( 18, 19, 23, 5 );
    pinMode( 5, OUTPUT );
    digitalWrite( 5, LOW );
#endif
    Wire.beginTransmission( 0x48 );
    const auto absent = Wire.endTransmission();
    SPI.beginTransaction( SPISettings( 1000000, MSBFIRST, SPI_MODE0 ) );
    const auto reply = SPI.transfer( 0xa5 );
    SPI.endTransaction();
    digitalWrite( 2, absent != 0 && reply == 0xa5 ? HIGH : LOW );
    Serial.println( absent != 0 && reply == 0xa5 ? "CA_IO_OK" : "CA_IO_FAILED" );
    return;
#endif
    WiFi.mode( WIFI_STA );
    WiFi.begin( "PICSimLabWifi", "" );
    while( WiFi.status() != WL_CONNECTED )
        delay( 10 );
#ifdef CA_ESP_PEER
    datagrams.begin( 4200 );
#else
    server.begin();
#endif
    digitalWrite( 4, HIGH );
    Serial.println( "CA_WIFI_READY" );
    Serial.println( WiFi.localIP() );
}

void loop()
{
#ifdef CA_ESP_IO
    delay( 10 );
    return;
#endif
#ifdef CA_ESP_PEER
#ifndef CA_ESP8266
    datagrams.beginPacket( IPAddress( 10, 0, 2, 15 ), 4200 );
    datagrams.print( "CA_PEER" );
    datagrams.endPacket();
#endif
    if( datagrams.parsePacket() )
    {
        char      bytes[16] = {};
        const int size = datagrams.read( bytes, sizeof( bytes ) );
#ifdef CA_ESP8266
        if( size == 7 && !memcmp( bytes, "CA_PEER", 7 ) )
        {
            digitalWrite( 2, HIGH );
            datagrams.beginPacket( datagrams.remoteIP(), datagrams.remotePort() );
            datagrams.print( "CA_ACK" );
            datagrams.endPacket();
        }
#else
        if( size == 6 && !memcmp( bytes, "CA_ACK", 6 ) )
            digitalWrite( 2, HIGH );
#endif
    }
    delay( CA_ESP_PEER_INTERVAL_MS );
#else
    WiFiClient client = server.available();
    if( !client )
    {
        delay( 10 ); // Yield while idle; bound HTTP accept latency to 10 ms.
        return;
    }
    while( client.connected() )
    {
        if( client.available() )
        {
            if( client.read() == '\n' )
            {
                client.print(
                        "HTTP/1.0 200 OK\r\nContent-Length: 19\r\nConnection: close\r\n\r\nCircuitAlive ESP OK\n" );
                digitalWrite( 2, HIGH );
                break;
            }
        }
        else
            delay( 1 );
    }
    client.stop();
#endif
}
#endif // CA_ESP_BLINK
