/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "esp_process.h"
#include "platform_runtime.h"
#include <nlohmann/json.hpp>
#include <chrono>
#include <atomic>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <thread>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif
namespace CIRCUITALIVE
{
namespace
{
    constexpr std::size_t MAX_FRAME = 40 * 1024 * 1024;
    using CLOCK = std::chrono::steady_clock;
} // namespace
struct ESP_PROCESS::IMPL
{
#ifdef _WIN32
    HANDLE      process = nullptr, input = nullptr, output = nullptr;
    static void Pipe( HANDLE& parent, HANDLE& child, bool writing )
    {
        static std::atomic<unsigned> sequence{ 0 };
        const auto          name = L"\\\\.\\pipe\\CircuitAlive-esp-" + std::to_wstring( GetCurrentProcessId() ) + L"-"
                                   + std::to_wstring( ++sequence );
        SECURITY_ATTRIBUTES attributes{ sizeof( attributes ), nullptr, TRUE };
        parent = CreateNamedPipeW( name.c_str(),
                                   ( writing ? PIPE_ACCESS_OUTBOUND : PIPE_ACCESS_INBOUND ) | FILE_FLAG_OVERLAPPED
                                           | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                   PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1,
                                   65536, 65536, 0, nullptr );
        if( parent == INVALID_HANDLE_VALUE )
        {
            parent = nullptr;
            throw std::runtime_error( "Cannot create ESP worker pipe" );
        }
        child = CreateFileW( name.c_str(), writing ? GENERIC_READ : GENERIC_WRITE, 0, &attributes, OPEN_EXISTING,
                             FILE_ATTRIBUTE_NORMAL, nullptr );
        if( child == INVALID_HANDLE_VALUE )
        {
            child = nullptr;
            CloseHandle( parent );
            parent = nullptr;
            throw std::runtime_error( "Cannot connect ESP worker pipe" );
        }
        OVERLAPPED pending{};
        pending.hEvent = CreateEventW( nullptr, TRUE, FALSE, nullptr );
        const bool connected =
                pending.hEvent && ( ConnectNamedPipe( parent, &pending ) || GetLastError() == ERROR_PIPE_CONNECTED );
        if( pending.hEvent )
            CloseHandle( pending.hEvent );
        if( !connected )
        {
            CloseHandle( child );
            CloseHandle( parent );
            child = parent = nullptr;
            throw std::runtime_error( "Cannot connect ESP worker pipe" );
        }
    }
    DWORD Transfer( HANDLE pipe, void* bytes, DWORD size, bool writing, CLOCK::time_point deadline )
    {
        OVERLAPPED pending{};
        pending.hEvent = CreateEventW( nullptr, TRUE, FALSE, nullptr );
        if( !pending.hEvent )
            throw std::runtime_error( "Cannot create ESP pipe event" );
        DWORD count = 0;
        bool  success = writing ? WriteFile( pipe, bytes, size, &count, &pending )
                                : ReadFile( pipe, bytes, size, &count, &pending );
        if( !success && GetLastError() == ERROR_IO_PENDING )
        {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>( deadline - CLOCK::now() ).count();
            HANDLE     handles[]{ pending.hEvent, process };
            const auto result = WaitForMultipleObjects( 2, handles, FALSE, DWORD( std::max<std::int64_t>( 0, left ) ) );
            if( result != WAIT_OBJECT_0 )
            {
                CancelIoEx( pipe, &pending );
                GetOverlappedResult( pipe, &pending, &count, TRUE );
                CloseHandle( pending.hEvent );
                throw std::runtime_error( "ESP worker timed out or exited" );
            }
            success = GetOverlappedResult( pipe, &pending, &count, FALSE );
        }
        CloseHandle( pending.hEvent );
        if( !success || !count )
            throw std::runtime_error( "ESP worker pipe disconnected" );
        return count;
    }
#else
    pid_t process = -1;
    int   socket = -1;
#endif
    std::string buffered;
    IMPL()
    {
        auto path = ExecutablePath().parent_path() / "circuitalive-esp-worker";
#ifdef _WIN32
        path += ".exe";
#endif
        if( const auto* overridePath = std::getenv( "CIRCUITALIVE_ESP_WORKER" ) )
            path = std::filesystem::u8path( overridePath );
#ifdef CIRCUITALIVE_ESP_WORKER_PATH
        if( !std::filesystem::is_regular_file( path ) )
            path = std::filesystem::u8path( CIRCUITALIVE_ESP_WORKER_PATH );
#endif
        if( !std::filesystem::is_regular_file( path ) )
            throw std::runtime_error( "ESP worker is not installed beside the simulation worker" );
#ifdef _WIN32
        HANDLE readIn = nullptr, writeOut = nullptr;
        try
        {
            Pipe( input, readIn, true );
            Pipe( output, writeOut, false );
        }
        catch( ... )
        {
            if( readIn )
                CloseHandle( readIn );
            if( writeOut )
                CloseHandle( writeOut );
            Close();
            throw;
        }
        HANDLE     errorOut = nullptr;
        const auto own = GetCurrentProcess();
        if( !DuplicateHandle( own, GetStdHandle( STD_ERROR_HANDLE ), own, &errorOut, 0, TRUE, DUPLICATE_SAME_ACCESS ) )
        {
            SECURITY_ATTRIBUTES attributes{ sizeof( attributes ), nullptr, TRUE };
            errorOut = CreateFileW( L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &attributes,
                                    OPEN_EXISTING, 0, nullptr );
        }
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof( startup );
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        startup.StartupInfo.hStdInput = readIn;
        startup.StartupInfo.hStdOutput = writeOut;
        startup.StartupInfo.hStdError = errorOut;
        SIZE_T attributeBytes = 0;
        InitializeProcThreadAttributeList( nullptr, 1, 0, &attributeBytes );
        std::vector<std::uint8_t> attributes( attributeBytes );
        startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>( attributes.data() );
        HANDLE     inherited[]{ readIn, writeOut, errorOut };
        const bool initialized = InitializeProcThreadAttributeList( startup.lpAttributeList, 1, 0, &attributeBytes );
        const bool restricted =
                initialized && errorOut && errorOut != INVALID_HANDLE_VALUE
                && UpdateProcThreadAttribute( startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                              sizeof( inherited ), nullptr, nullptr );
        PROCESS_INFORMATION info{};
        std::wstring        command = L"\"" + path.wstring() + L"\"";
        const bool started = restricted
                             && CreateProcessW( path.c_str(), command.data(), nullptr, nullptr, TRUE,
                                                CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                                                &startup.StartupInfo, &info );
        if( initialized )
            DeleteProcThreadAttributeList( startup.lpAttributeList );
        CloseHandle( readIn );
        CloseHandle( writeOut );
        if( errorOut && errorOut != INVALID_HANDLE_VALUE )
            CloseHandle( errorOut );
        if( !started )
        {
            Close();
            throw std::runtime_error( "Cannot start ESP worker" );
        }
        process = info.hProcess;
        CloseHandle( info.hThread );
#else
        int pair[2];
        if( socketpair( AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair ) )
            throw std::runtime_error( "Cannot create ESP worker socket" );
        for( auto& fd : pair )
            if( fd < 3 )
            {
                int replacement = fcntl( fd, F_DUPFD_CLOEXEC, 3 );
                if( replacement < 0 )
                {
                    close( pair[0] );
                    close( pair[1] );
                    throw std::runtime_error( "Cannot duplicate ESP worker socket" );
                }
                close( fd );
                fd = replacement;
            }
        posix_spawn_file_actions_t actions;
        int                        result = posix_spawn_file_actions_init( &actions );
        if( result )
        {
            close( pair[0] );
            close( pair[1] );
            throw std::runtime_error( "Cannot prepare ESP worker" );
        }
        auto check = [&]( int status )
        {
            if( !result )
                result = status;
        };
        check( posix_spawn_file_actions_adddup2( &actions, pair[1], 0 ) );
        check( posix_spawn_file_actions_adddup2( &actions, pair[1], 1 ) );
        check( posix_spawn_file_actions_addclose( &actions, pair[0] ) );
        check( posix_spawn_file_actions_addclose( &actions, pair[1] ) );
        const auto name = path.string();
        char*      args[] = { const_cast<char*>( name.c_str() ), nullptr };
        if( !result )
            result = posix_spawn( &process, name.c_str(), &actions, nullptr, args, environ );
        posix_spawn_file_actions_destroy( &actions );
        close( pair[1] );
        socket = pair[0];
        if( result )
        {
            Close();
            throw std::runtime_error( "Cannot start ESP worker: " + std::string( std::strerror( result ) ) );
        }
        const int flags = fcntl( socket, F_GETFL );
        fcntl( socket, F_SETFL, flags | O_NONBLOCK );
#endif
    }
    ~IMPL() { Close(); }
    void Close() noexcept
    {
#ifdef _WIN32
        if( input )
        {
            CloseHandle( input );
            input = nullptr;
        }
        if( output )
        {
            CloseHandle( output );
            output = nullptr;
        }
        if( process )
        {
            if( WaitForSingleObject( process, 500 ) != WAIT_OBJECT_0 )
            {
                TerminateProcess( process, 1 );
                WaitForSingleObject( process, 500 );
            }
            CloseHandle( process );
            process = nullptr;
        }
#else
        if( socket >= 0 )
        {
            shutdown( socket, SHUT_RDWR );
            close( socket );
            socket = -1;
        }
        if( process > 0 )
        {
            for( unsigned i = 0; i < 50; ++i )
            {
                const auto status = waitpid( process, nullptr, WNOHANG );
                if( status == process || ( status < 0 && errno == ECHILD ) )
                {
                    process = -1;
                    return;
                }
                std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) );
            }
            kill( process, SIGKILL );
            while( waitpid( process, nullptr, 0 ) < 0 && errno == EINTR )
            {
            }
            process = -1;
        }
#endif
    }
    void Wait( bool write, CLOCK::time_point deadline )
    {
        for( ;; )
        {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>( deadline - CLOCK::now() ).count();
            if( left <= 0 )
                throw std::runtime_error( "ESP worker timed out" );
#ifdef _WIN32
            return; // Overlapped Transfer waits on both the pipe and child.
#else
            pollfd    fd{ socket, short( write ? POLLOUT : POLLIN ), 0 };
            const int status = poll( &fd, 1, int( left ) );
            if( status < 0 && errno == EINTR )
                continue;
            if( status <= 0 )
                throw std::runtime_error( "ESP worker timed out or disconnected" );
            return;
#endif
        }
    }
    std::string Exchange( const std::string& request )
    {
        if( request.empty() || request.size() > MAX_FRAME || request.find( '\n' ) != std::string::npos )
            throw std::runtime_error( "Invalid ESP worker request" );
        const auto  deadline = CLOCK::now() + std::chrono::seconds( 10 );
        const auto  line = request + '\n';
        std::size_t sent = 0;
        while( sent < line.size() )
        {
            Wait( true, deadline );
#ifdef _WIN32
            const auto count = Transfer( input, const_cast<char*>( line.data() + sent ), DWORD( line.size() - sent ),
                                         true, deadline );
#else
            const auto count = send( socket, line.data() + sent, line.size() - sent, MSG_NOSIGNAL );
            if( count < 0 && ( errno == EINTR || errno == EAGAIN ) )
                continue;
            if( count <= 0 )
                throw std::runtime_error( "ESP worker write failed" );
#endif
            sent += count;
        }
        for( ;; )
        {
            const auto end = buffered.find( '\n' );
            if( end != std::string::npos )
            {
                auto result = buffered.substr( 0, end );
                buffered.erase( 0, end + 1 );
                return result;
            }
            Wait( false, deadline );
            char bytes[16384];
#ifdef _WIN32
            const auto count = Transfer( output, bytes, sizeof( bytes ), false, deadline );
#else
            const auto count = recv( socket, bytes, sizeof( bytes ), 0 );
            if( count < 0 && ( errno == EINTR || errno == EAGAIN ) )
                continue;
            if( count <= 0 )
                throw std::runtime_error( "ESP worker read failed" );
#endif
            buffered.append( bytes, count );
            if( buffered.size() > MAX_FRAME )
                throw std::runtime_error( "ESP worker response exceeds its bound" );
        }
    }
};
ESP_PROCESS::ESP_PROCESS() :
        m_impl( std::make_unique<IMPL>() )
{
}
ESP_PROCESS::~ESP_PROCESS() = default;
std::string ESP_PROCESS::Exchange( const std::string& request )
{
    if(request.starts_with("{\"op\":\"restart\""))
    {
        const auto value=nlohmann::json::parse(request);
        auto replacement=std::make_unique<IMPL>();
        const auto reply=replacement->Exchange(value.at("configuration").dump());
        if(!nlohmann::json::parse(reply).contains("error"))m_impl=std::move(replacement);
        return reply;
    }
    try
    {
        return m_impl->Exchange( request );
    }
    catch( ... )
    {
        m_impl->Close();
        throw;
    }
}
} // namespace CIRCUITALIVE
