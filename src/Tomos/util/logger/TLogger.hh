#pragma once

#include <deque>
#include <mutex>
#include <source_location>
#include <sstream>
#include <string>
#include <vector>

namespace Tomos
{
    enum class TLogLevel
    {
        INFO,
        DEBUG,
        WARN,
        ERROR
    };

    enum class TLogDestination
    {
        CONSOLE,
        FILE
    };

    struct TLogEntry
    {
        TLogLevel   m_level = TLogLevel::INFO;
        std::string m_time;
        std::string m_function;
        std::string m_message;
    };

    class TLogger
    {
    public:
        static constexpr size_t g_kRingCapacity = 512;

        static TLogger& getInstance();

        typedef std::ostream& ( *ManipFn )( std::ostream& );

        // Emit one complete line under a single lock (console + ring).
        static void emitLine( TLogLevel p_level, std::source_location p_location, std::string p_message );

        TLogger( const TLogger& )            = delete;
        TLogger& operator=( const TLogger& ) = delete;

        static std::vector<TLogEntry> snapshotRing();
        static void                   clearRing();

    private:
        TLogger()  = default;
        ~TLogger() = default;

        std::mutex            m_mutex{};
        std::deque<TLogEntry> m_ring;

        static std::string getTimestamp();
        static std::string getPrefix( TLogLevel p_level, const std::string& p_timestamp );
    };

    class TLogLine
    {
    public:
        explicit TLogLine( TLogLevel p_level, std::source_location p_location = std::source_location::current() ) :
            m_level( p_level ), m_location( p_location ), m_active( true )
        {
        }

        ~TLogLine()
        {
            if ( m_active ) TLogger::emitLine( m_level, m_location, m_buf.str() );
        }

        TLogLine( const TLogLine& )            = delete;
        TLogLine& operator=( const TLogLine& ) = delete;

        TLogLine( TLogLine&& p_other ) noexcept :
            m_level( p_other.m_level ), m_location( p_other.m_location ), m_buf( std::move( p_other.m_buf ) ), m_active( p_other.m_active )
        {
            p_other.m_active = false;
        }

        TLogLine& operator=( TLogLine&& p_other ) noexcept
        {
            if ( this != &p_other )
            {
                if ( m_active ) TLogger::emitLine( m_level, m_location, m_buf.str() );
                m_level          = p_other.m_level;
                m_location       = p_other.m_location;
                m_buf            = std::move( p_other.m_buf );
                m_active         = p_other.m_active;
                p_other.m_active = false;
            }
            return *this;
        }

        template<typename T>
        TLogLine& operator<<( const T& p_message )
        {
            if ( m_active ) m_buf << p_message;
            return *this;
        }

        TLogLine& operator<<( TLogger::ManipFn p_manip )
        {
            if ( m_active ) p_manip( m_buf );
            return *this;
        }

    private:
        TLogLevel            m_level = TLogLevel::INFO;
        std::source_location m_location{};
        std::ostringstream   m_buf;
        bool                 m_active = false;
    };

}  // namespace Tomos


#define TLOG_INFO() Tomos::TLogLine( Tomos::TLogLevel::INFO )
#define TLOG_WARN() Tomos::TLogLine( Tomos::TLogLevel::WARN )
#define TLOG_ERROR() Tomos::TLogLine( Tomos::TLogLevel::ERROR )

// Warn at most once per call site: TLOG_WARN_ONCE() << "...";
#define TLOG_WARN_ONCE()                              \
    if ( static bool s_tlogOnce = false; s_tlogOnce ) \
    {                                                 \
    }                                                 \
    else if ( ( s_tlogOnce = true ) )                 \
    TLOG_WARN()

#ifndef TOMOS_DEBUG
#define TOMOS_DEBUG 0
#endif

#if TOMOS_DEBUG
#define TLOG_DEBUG() Tomos::TLogLine( Tomos::TLogLevel::DEBUG )
#else
#define TLOG_DEBUG() \
    if ( false ) Tomos::TLogLine( Tomos::TLogLevel::DEBUG )
#endif
