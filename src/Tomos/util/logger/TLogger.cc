#include "TLogger.hh"

#include <chrono>
#include <ctime>
#include <iomanip>
#include <source_location>

namespace Tomos
{
    TLogger& TLogger::getInstance()
    {
        static TLogger instance;
        return instance;
    }

    void TLogger::emitLine( TLogLevel p_level, const std::source_location p_location, std::string p_message )
    {
        // Timestamp outside the lock — localtime_r is thread-safe; avoid holding mutex for I/O prep.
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
        switch ( p_level )
        {
            case TLogLevel::DEBUG:
                return "\033[32m" + p_timestamp + "[DEBUG] ";
            case TLogLevel::INFO:
                return "\033[36m" + p_timestamp + "[INFO]  ";
            case TLogLevel::WARN:
                return "\033[33m" + p_timestamp + "[WARN]  ";
            case TLogLevel::ERROR:
                return "\033[31m" + p_timestamp + "[ERROR] ";
            default:
                break;
        }

        return p_timestamp;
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
