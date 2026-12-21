/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace CIRCUITALIVE
{
struct HOST_CONNECTION_CONFIG
{
    std::string id, transport = "pty", endpoint, address = "127.0.0.1";
    unsigned port = 0, localPort = 0, baud = 115200, dataBits = 8;
    std::string parity = "none", flow = "none";
    double stopBits = 1;
    bool reconnect = true;
    bool autoOpen = true;
    std::size_t queueBytes = 65536;
    // Effective model options are part of the consent scope, never a permission.
    std::string contextJson = "{}";
};
struct HOST_CONNECTION_STATUS
{
    std::string id, transport, state, endpoint, error;
    std::string lastTx, lastRx;
    std::uint64_t transmitted = 0, received = 0, dropped = 0, framingErrors = 0;
    std::size_t queuedTx = 0, queuedRx = 0;
    double lagSeconds = 0;
};

/** Only the I/O thread calls a backend. No simulation or GUI object crosses this API.
 * Read/Write are nonblocking (or bounded by a short platform-specific deadline).
 * Read returns one packet (including an empty packet), or nullopt when idle.
 * Write returns the accepted prefix, or nullopt when it would block. A datagram
 * backend accepts all or none. Stream backends may return any available byte chunk.
 */
class HOST_BACKEND
{
public:
    virtual ~HOST_BACKEND() = default;
    virtual void Open( const HOST_CONNECTION_CONFIG& ) = 0;
    virtual std::optional<std::vector<std::uint8_t>> Read() = 0;
    virtual std::optional<std::size_t> Write( const std::uint8_t*, std::size_t ) = 0;
    virtual std::string State() const = 0;
    virtual std::string Endpoint() const = 0;
    virtual std::string LastError() const { return {}; }
    /// Called on the I/O thread. Protocol timers use confirmed simulation time.
    virtual void Synchronize( double ) {}
    virtual std::optional<unsigned> SerialBaud() const { return {}; }
    virtual void Pause( bool ) {}
};

/** One service per solver domain, independent of component/register models.
 * All queues are bounded; Stop joins the I/O thread and closes owned OS resources.
 * External input enters only when a model consumes it at an accepted simulation point.
 * Pause keeps the OS endpoint and buffers alive. Resume starts a new wall-clock epoch.
 */
class HOST_BRIDGE
{
public:
    using FACTORY = std::function<std::unique_ptr<HOST_BACKEND>()>;
    HOST_BRIDGE();
    ~HOST_BRIDGE();
    HOST_BRIDGE( const HOST_BRIDGE& ) = delete;
    HOST_BRIDGE& operator=( const HOST_BRIDGE& ) = delete;
    void RegisterBackend( const std::string&, FACTORY );
    /// Grants come from the trusted host after consent, never from a model file.
    /// Reconfiguration revokes all previous grants. Empty grants deny all I/O.
    void Configure( const std::vector<HOST_CONNECTION_CONFIG>&,
                    const std::vector<std::string>& aAccessGrants = {} );
    static std::string AccessKey( const HOST_CONNECTION_CONFIG& );
    /// Open resources only when the first accepted simulation point is reached.
    void Activate();
    /// Open/close a previously approved, fixed endpoint on the I/O thread.
    void SetEnabled( const std::string&, bool );
    void Stop();
    bool Send( const std::string&, std::vector<std::uint8_t> );
    bool TransmitReady( const std::string&, std::size_t aRequired = 1 ) const;
    std::vector<std::uint8_t> Receive( const std::string&, std::size_t aMaximum = 4096 );
    std::optional<std::vector<std::uint8_t>> ReceivePacket( const std::string& );
    void FramingError( const std::string& );
    void ReportError( const std::string&, const std::string&, std::size_t dropped = 0 );
    std::vector<HOST_CONNECTION_STATUS> Status() const;
    bool Empty() const;
    void Pause( bool );
    void Synchronize( double aAcceptedTime );
    static std::vector<std::string> SerialPorts();
    static void Validate( const HOST_CONNECTION_CONFIG& );
private:
    struct IMPL;
    std::unique_ptr<IMPL> m_impl;
};
}
