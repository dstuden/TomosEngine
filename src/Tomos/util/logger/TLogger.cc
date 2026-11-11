#include "TLogger.hh"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <source_location>

#include "Tomos/util/reflect/TReflectEnum.hh"

namespace Tomos
{
    TLogger& TLogger::getInstance()
    {
        static TLogger instance;
        return instance;
    }

    void TLogger::emitLine( TLogLevel p_level, const std::source_location p_location, std::string p_message )
    {
        // Timestamp outside the lock - localtime_r is thread-safe; avoid holding mutex for I/O prep.
        const std::string timestamp = getTimestamp();
        const std::string prefix    = getPrefix( p_level, timestamp );
        const char*       function  = p_location.function_name();

        TLogger&                    instance = getInstance();
        std::lock_guard<std::mutex> lock( instance.m_mutex );

        std::cout << "\033[0m\n" << prefix << ' ' << function << ": " << p_message << std::flush;

        TLogEntry entry;
        entry.m_level    = p_level;
        entry.m_time     = timestamp;
        entry.m_function = function;
        entry.m_message  = std::move( p_message );
        instance.m_ring.push_back( std::move( entry ) );
        while ( instance.m_ring.size() > g_kRingCapacity ) instance.m_ring.pop_front();
    }

    std::string TLogger::getPrefix( TLogLevel p_level, const std::string& p_timestamp )
    {
        const char* color = nullptr;
        switch ( p_level )
        {
            case TLogLevel::DEBUG:
                color = "\033[32m";
                break;
            case TLogLevel::INFO:
                color = "\033[36m";
                break;
            case TLogLevel::WARN:
                color = "\033[33m";
                break;
            case TLogLevel::ERROR:
                color = "\033[31m";
                break;
            default:
                break;
        }
        if ( color == nullptr ) return p_timestamp;
        return std::string( color ) + p_timestamp + "[" + std::string( Reflect::enumNameOr( p_level, "INFO" ) ) + "] ";
    }

    std::string TLogger::getTimestamp()
    {
        const auto now      = std::chrono::system_clock::now();
        const auto timeTNow = std::chrono::system_clock::to_time_t( now );
        const auto ms       = std::chrono::duration_cast<std::chrono::milliseconds>( now.time_since_epoch() ) % 1000;

        std::tm localTm{};
        localtime_r( &timeTNow, &localTm );

        std::ostringstream oss;
        oss << '[' << std::put_time( &localTm, "%Y-%m-%d %H:%M:%S" ) << '.' << std::setfill( '0' ) << std::setw( 3 ) << ms.count() << "] ";
        return oss.str();
    }

    std::vector<TLogEntry> TLogger::snapshotRing()
    {
        TLogger&                    instance = getInstance();
        std::lock_guard<std::mutex> lock( instance.m_mutex );
        return { instance.m_ring.begin(), instance.m_ring.end() };
    }

    void TLogger::clearRing()
    {
        TLogger&                    instance = getInstance();
        std::lock_guard<std::mutex> lock( instance.m_mutex );
        instance.m_ring.clear();
    }
}  // namespace Tomos
